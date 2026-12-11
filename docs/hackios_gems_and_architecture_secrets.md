# HackiOS: Kompendium Znajdziek Technicznych, Trików i Architektury XNU/Darwin na Snapdragonie 665 (Xiaomi Redmi Note 8T willow)

Data: 21 listopada 2026  
Projekt: HackiOS (port iOS 16.5 Darwin 22.5.0 / XNU 8796.121.2 arm64 na Xiaomi Redmi Note 8T)  
Źródła pierwotne: `willow-hackios`, `upstream-hakios`, `willow-hackios-userland`, `upstream-sweet-clean`, `redmi8tios`

---

## 1. Architektura Dual-Core Boot & Pętla Rezydentna UEFI

### Dlaczego XNU MUSI startować na Rdzeniu 1 (`bootcpu=1 core=1`)?
W implementacji firmware Qualcomm Mu-Silicium UEFI (`SILICIUM_UEFI_willow.fd`) usługi wykonawcze (`Runtime Services` i `EFI_BLOCK_IO_PROTOCOL`) są synchroniczne, jednowątkowe i powiązane z procesorem rozruchowym (Bootstrap Processor - **Core 0**, MPIDR `0x000`).

- **Źródło:** [loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c#L2443-L2573) oraz [redwood_ufs.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/dev/redwood_ufs.c#L1585-L1615).
- **Zasada działania:**
  1. Bootloader `loader.c` nie wywołuje `ExitBootServices()`. Zamiast tego pozostaje rezydentny w pamięci RAM poza oknem adresowym XNU (na adresie fizycznym `0x61000000`).
  2. Core 0 wchodzi w nieskończoną pętlę nasłuchującą `run_on_other_cpu()`, cyklicznie wywołując `block_poll()` co kilkadziesiąt mikrosekund.
  3. Core 1 zostaje wybudzony za pomocą standardowego wywołania PSCI `CPU_ON` (`0x84000003` lub `0xC4000003` przez `hvc #0`) pod adres `other_cpu_entry`.
  4. Core 1 przechodzi od razu do wykonywania wektora jądra XNU (`jump_to_kernel()`).

### Spójność pamięci podręcznej (Cache Coherency) przed PSCI
Gdy nowy rdzeń Cortex-A73/A53 (Kryo 260) startuje w architekturze ARM64 po wywołaniu PSCI `CPU_ON`, jego jednostka MMU oraz pamięci podręczne L1/L2 są **całkowicie wyłączone** (SCTLR_EL1.M=0, C=0, I=0). Wszystkie odczyty wykonywane przez ten rdzeń trafiają bezpośrednio do fizycznej pamięci DRAM.
- Jeśli Core 0 zmodyfikował struktury startowe (`other_cpu_start`, `other_cpu_stage`, wektory wyjątków) w swoim lokalnym cache L1/L2, Core 1 odczyta z pamięci DRAM nieaktualne dane lub zera, co doprowadzi do natychmiastowego zawieszenia CPU.
- **Trik w loader.c:**
  ```c
  clean_dcache((uintptr_t)&other_cpu_start, (uintptr_t)&other_cpu_start + sizeof(other_cpu_start));
  clean_dcache((uintptr_t)&other_cpu_stage, (uintptr_t)&other_cpu_stage + 8);
  clean_dcache((uintptr_t)&other_cpu_entry, (uintptr_t)&other_cpu_entry + 0x1000);
  ```
  Każda linia cache zawierająca kod lub dane dla Core 1 jest fizycznie wypychana do RAM za pomocą instrukcji `dc cvac`.

### Protokół Mailbox UFS/eMMC (`ufs_shared_pa = 0x6102a000`)
- **Źródło:** [loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c#L2217-L2260), [redwood_ufs.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/dev/redwood_ufs.c#L1590-L1610).
- Komunikacja między XNU a UEFI odbywa się bez przerwań, poprzez współdzieloną strukturę `loader_block`:
  - `ufs_page->command`: 0 = odczyt, 1 = zapis.
  - `ufs_page->part`: numer partycji GPT.
  - `ufs_page->lba`: logiczny numer bloku.
  - `ufs_page->buffer_pa`: fizyczny bufor DMA (4 MB, wyrównany do `0x2000`).
  - `ufs_page->status`: 1 = oczekuje, 2 = wykonano pomyślnie.
- Core 0 w `block_poll()` bada pole `status`. Gdy pojawi się 1, wykonuje odczyt przez protokół UEFI `bio->read_blocks()` w czasie ok. $27\ \mu\text{s}$ dla bloku 4 KB i ustawia status na 2.

---

## 2. Pamięć Masowa, APFS Multi-Container i Pivot-Root

### Wielokontenerowa struktura obrazu `system.apfs` (2.41 GB)
Na urządzeniu z systemem iOS partycja systemowa to nie jest pojedynczy wolumen Unixowy, lecz sklejka wielu kontenerów APFS.
- **Źródło:** [userland/build.sh](file:///C:/Users/patry/Desktop/upstream-hakios/userland/build.sh#L530-L580), [tools/flash_system_chunks.py](file:///C:/Users/patry/Desktop/willow-hackios/tools/flash_system_chunks.py).
- **Składniki `system.apfs` wgrane na `/dev/block/by-name/system` (`mmcblk0p86`):**
  1. **Kontener 0 (`rootfs.apfs`, 1,600,471,040 bajtów):** Prawdziwy rootfs iOS 16.5 z Apple'owskim `/sbin/launchd` (541 KB), strukturą `/System/Library` oraz szkieletem katalogów.
  2. **Kontener 1 (`cryptex_os.apfs`, 923,623,424 bajtów):** Kontener OS Cryptex zawierający `/usr/lib/dyld` (922 KB) oraz monolityczny `dyld_shared_cache_arm64` (~1.1 GB podzielony na segmenty).
  3. **Kontener 2 (`cryptex-app.dmg`, ~10 MB):** App Cryptex z zasobami aplikacji systemowych (m.in. Safari, MobileStore).

### Podmontowywanie subkontenerów APFS w XNU
Sterownik APFS w XNU został zmodyfikowany tak, aby rozpoznawać numery kontenerów w łańcuchu ścieżki blokowej:
- `/dev/ufs_system` -> Kontener 0 (rootfs).
- `/dev/ufs_system,c=1` -> Kontener 1 (OS Cryptex).
- `/dev/ufs_system,c=2` -> Kontener 2 (App Cryptex).
Dzięki temu jeden fizyczny dysk/partycja dostarcza niezależne wolumeny APFS bez potrzeby partycjonowania GPT!

### Atomowy Pivot-Root (`kern.redwood_switch_root`)
- **Źródło:** [init.c](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/src/init.c#L183-L269).
1. XNU startuje z mikroskopijnym ramdyskiem `md0` (4 MB) jako tymczasowym rootem `/`.
2. Proces `init` (PID 1) montuje `/dev/ufs_system` pod `/flash`.
3. Tworzone są syntetyczne katalogi (`synthetic_dir` przez `sysctl kern.apfs_synthetic`):
   - `/flash/redwood`
   - `/flash/private/preboot`
4. Wywoływane jest jądrowe przełączenie korzenia:
   ```c
   sysctlbyname("kern.redwood_switch_root", NULL, NULL, "/flash private/preboot", 22);
   ```
   W tym momencie XNU atomowo podmienia `vfs_root` procesu i systemu na `/flash`. Stary ramdysk zostaje przeniesiony do `/private/preboot`, a proces wykonuje `chdir("/")`.
5. Następuje montaż Cryptexów:
   - `/dev/ufs_system,c=1` montuje się w `/private/preboot/Cryptexes/OS` (skąd `/System/Cryptexes/OS` bierze `dyld` i `shared_cache`).
   - `/dev/ufs_system,c=2` montuje się w `/private/preboot/Cryptexes/App`.

---

## 3. Zagadka ENOENT w `/sbin/launchd` (Mechanizm Mach-O)

W logach rozruchu pojawił się błąd:
```text
$ exec /sbin/launchd
/sbin/launchd: No such file or directory
```
Mimo że binarka `/sbin/launchd` fizycznie znajdowała się na ramdysku, jądro zwróciło kod `ENOENT` (errno 2).

### Dlaczego tak się dzieje?
W systemie Darwin (XNU) funkcja jądra `exec_activate_image()` ([kern_exec.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/kern/kern_exec.c)) analizuje strukturę nagłówka Mach-O 64-bit:
1. Dla binarek statycznych (jak nasz mały `init` z `libmini`) nagłówek zawiera jedynie segmenty `__TEXT` i `__DATA`. Taka binarka ładuje się od razu do pamięci.
2. Binarka `/sbin/launchd` jest binarką dynamiczną (`MH_EXECUTE`) i posiada komendę załadowczą:
   ```text
   LC_LOAD_DYLINKER: /usr/lib/dyld
   ```
3. Zanim XNU uruchomi choćby jedną instrukcję `launchd`, jądro wykonuje wywołanie `namei()` w celu zlokalizowania pliku linkera `/usr/lib/dyld` na aktualnym systemie plików root.
4. **Gdy switch-root nie nastąpił** (przez błąd I/O na UFS), rootem pozostał ramdysk 4 MB. Na ramdysku nie ma katalogu `/usr/lib/dyld`.
5. Wyszukiwanie ścieżki `/usr/lib/dyld` zwraca `ENOENT`. Jądro XNU propaguje ten błąd w górę jako wynik wywołania systemowego `execve()`.
6. Powłoka `/etc/rc` formatuje ten błąd jako: `/sbin/launchd: No such file or directory`.

---

## 4. Wyświetlacz, Grafika i Przyspieszenie Sprzętowe

### Adreno 610 (GPU bez GMU) w Snapdragonie 665
- **Źródło:** [redwood_a610.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/dev/redwood_a610.c#L1-L78).
- W przeciwieństwie do Adreno 642L (SM7325), układ Adreno 610 w Snapdragonie 665 **nie posiada dedykowanego mikrokontrolera GMU** (Graphics Management Unit).
- Zasilaniem GPU sterują dwa wbudowane przełączniki zasilania GDSC w kontrolerze zegarów `gpucc-trinket`:
  - `CX GDSC` (`0x0599106c`): szyna logiczna, interfejs magistrali, IOMMU SMMU (`0x059a0000`).
  - `GX GDSC` (`0x0599100c`): rdzeń renderujący 3D.
- **Wyjście z trybu Secure Mode:** Rdzeń GPU po resecie startuje w trybie chronionym TrustZone (Secure Mode). Dopóki TrustZone nie załaduje mikrokodu zap shadera (`a610_zap`, PAS ID 13) przez SMC, rasteryzatory koloru odrzucają nieszyfrowane zápisy do pamięci DRAM. Po wywołaniu `a610_zap=1` silnik 2D rysuje bezpośrednio do bufora ramki.

### Bufor ramki i CoreAnimation (`fb_gpu=1`)
- Panel Novatek NT36672A ma rozdzielczość $1080 \times 2340$ px ($4320$ bajtów na wiersz w formacie BGRA32).
- Bufor ramki znajduje się pod adresem fizycznym `0x5C000000` (zadeklarowany w Mu-Silicium jako `Display Reserved`).
- Sterownik `MiniIOMobileFramebuffer.cpp` udostępnia wirtualną usługę `IOMobileFramebuffer`.
- Silnik 2D GPU kopiuje skomponowane klatki CoreAnimation do bufora panelu, odciążając procesor CPU.
- **Uwaga na stabilność:** W `README.md` udokumentowano, że `backboardd` może ulec awarii z sygnałem `SIGBUS`, gdy włączone jest `glasync=1` równocześnie z zapisem na `/var`. Do stabilnego pierwszego rozruchu zaleca się `glasync=0`.

---

## 5. Ekran Dotykowy Novatek NT36672A i Obsługa Wejścia

### Brak pamięci Flash w kontrolerze dotyku
- **Źródło:** [redwood_novatek.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/dev/redwood_novatek.c#L1-L60).
- Kontroler dotyku Novatek NT36672A (panel Tianma) nie posiada nieulotnej pamięci flash na swój firmware. Po każdym resecie zasilania układ jest "pusty".
- Podczas rozruchu z parametrem `touchscreen=1`, sterownik XNU włącza zegary magistrali SPI na porcie QUP 0 (Serial Engine 2), podnosi linię resetu i wgrywa strumień binarny firmware `novatek_ts_tianma_fw.bin` bezpośrednio do SRAM kontrolera.
- Odpytywanie dotyku odbywa się w pętli FIFO 100 razy na sekundę (`touch_poll_us=10000`), odczytując pakiety 6-bajtowe dla maksymalnie 10 punktów dotyku pod adresem `0x21c00`.

### Wstrzykiwanie wirtualnego sterownika HID (`inject.c`)
- **Źródło:** [inject.c](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/src/inject.c#L1-L35).
- Stockowy proces `backboardd` w iOS oczekuje zamkniętego sterownika Apple Multitouch Driver. Ponieważ go nie ma, biblioteka `libredwood.dylib` wstrzykiwana do `backboardd` przez `DYLD_INSERT_LIBRARIES`:
  1. Podmienia wirtualne tablice obiektów C++ w `QuartzCore`.
  2. Tworzy wirtualną usługę HID, która czyta próbki z `/dev/redwood-touch` i przekształca je w natywne zdarzenia Apple IOHIDEvent.
  3. Wyłącza 5-sekundowy timeout oczekiwania na brakujący czujnik światła otoczenia (ALS).

---

## 6. Obejścia w SpringBoard (`inject_sb.c`)

Plik `libredwood-sb.dylib` ([inject_sb.c](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/src/inject_sb.c)) implementuje kluczowe poprawki umożliwiające działanie interfejsu graficznego iOS:
1. **Fałszowanie aktywacji telefonu:** Stockowy SpringBoard odpytuje proces `mobileactivationd`. W przypadku braku odpowiedzi uznaje urządzenie za zablokowane i zamiast Home Screena wyświetla ekran powitalny "Hello" lub blokadę aktywacji. `inject_sb.c` przechwytuje zapytania i zwraca stan "Activated".
2. **Wyłączenie Setup Assistant:** Asystent pierwszej konfiguracji zostaje całkowicie pominięty.
3. **Zapobieganie czarnemu ekranowi przy długim dotknięciu:** Na iOS 16 długie przytrzymanie tapety wywołuje Poster Switcher (wybór ekranów blokady). W środowisku bez pełnego akceleratora Apple Metal okno to renderuje się jako czarny ekran. Funkcja `poster_switcher_allowed()` w `inject_sb.c` blokuje tę akcję.
4. **Zdalne sterowanie zdarzeniami Darwin Notify:**
   - `notify_post("com.redwood.unlock")` -> automatycznie wykonuje "Swipe up to unlock".
   - `notify_post("com.redwood.switcher")` -> otwiera przełącznik aplikacji.
   - `notify_post("com.redwood.layers")` -> zrzuca do konsoli hierarchię warstw CoreAnimation.

---

## 7. Zarządzanie Zasilaniem i Ciasteczka Resetu Qualcomm

### Dlaczego telefon restartował zamiast się wyłączyć?
- **Źródło:** [loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c#L4597-L4601), [research_poweroff_reboot_cookies_and_ios_presence.md](file:///C:/Users/patry/Desktop/willow-hackios/docs/research_poweroff_reboot_cookies_and_ios_presence.md).
1. **Zerowanie PSHOLD:** W poprzedniej wersji bootloadera funkcja wyłączania zasilania zapisywała 0 do rejestru `QCOM_TCSR_PSHOLD` (`0x0440B000`). W układach Qualcomm zerowanie linii PSHOLD jest interpretowane przez PMIC jako **twardy restart awaryjny (Hard Reboot)**, co powoduje natychmiastowe ponowne włączenie telefonu!
2. **Kabel USB i napięcie $V_{BUS}$:** Układ PMIC PM6125 posiada sprzętową logikę rozruchu PON. Jeżeli kabel USB jest wpięty ($V_{BUS} > 4.4$ V), kontroler zasilania po odebraniu sygnału shutdown automatycznie budzi telefon do trybu ładowania offline.  
   **Rozwiązanie:** Czyste wyłączenie telefonu wymaga wywołania `psci_call(PSCI_SYSTEM_OFF, 0, 0, 0)` oraz fizycznego odłączenia kabla USB.

### Ciasteczka Qualcomm IMEM dla trybów rozruchu
Adres rejestru IMEM Cookie na Snapdragonie 665: `0x0C12565C` (lub `0x146bf040` w zależności od mapowania MMU):
- **Fastboot Mode:** Wpisanie wartości `0x77665500`.
- **Recovery Mode (OrangeFox/TWRP):** Wpisanie wartości `0x77665502` (wartość `0x77665501` to zwykły restart do systemu Android!).
Po zapisaniu cookie do IMEM należy wywołać restart przez PSCI `PSCI_SYSTEM_RESET` bez zerowania PSHOLD, co gwarantuje zachowanie zawartości pamięci SRAM IMEM dla bootloadera ABL.

---

## Podsumowanie i Gotowość Sprzętu

Wszystkie powyższe "znajdźki" i mechanizmy zostały zintegrowane w kodzie:
1. `system.apfs` (2.41 GB) z trzema kontenerami leży w pamięci flash `/dev/block/by-name/system`.
2. Bootloader z wymuszeniem `bootcpu=1 core=1` oraz menu graficznym znajduje się w `/dev/block/by-name/boot`.
3. Pętla rezydentna na Core 0 jest gotowa obsłużyć UFS request 1 bez 20-sekundowego timeoutu.
4. Telefon w OrangeFox Recovery czeka na polecenie `adb reboot`.
