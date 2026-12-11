# Przewodnik Badawczy: Uruchomienie Jądra XNU oraz Instalacja iOS 16.7 na Xiaomi Redmi Note 8T (willow / SM6125)

**Data publikacji:** 21 listopada 2026  
**Projekt:** HackiOS Willow Port (Redmi Note 8T)  
**Cel techniczny:** Uruchomienie pełnego jądra Darwin/XNU oraz przygotowanie i wdrożenie obrazu **iOS 16.7** (build `20H350` / `20H18`, iPhone X `iPhone10,3`) na procesorze Qualcomm Snapdragon 665 (SM6125 Trinket, Adreno 610).  
**Kluczowe źródła pierwotne:**
- Apple Open Source: `xnu-8796.121.2` (iOS 16.5) oraz `xnu-8796.141.3` (iOS 16.6 / 16.7)
- Architektura i kod HackiOS: `xnuloader/loader.c`, `common/build.sh`, `userland/build.sh`, `tools/apfs/mkapfs.py`
- Specyfikacja Qualcomm SM6125 Trinket: GCC clock controller, SPMI Arbiter v5, Adreno 610 GPUCC
- Firmware Apple IPSW: `iPhone10,3,iPhone10,6_16.7.10_20H350_Restore.ipsw`

---

## 1. Jak sprawić, aby jądro XNU odpaliło na Qualcomm SM6125 (willow)

XNU jest jądrem zaprojektowanym przez Apple wyłącznie dla własnych układów SoC (seria Apple A / Apple M). Nie posiada natywnej obsługi platform Qualcomm. Aby uruchomić je na Redmi Note 8T, łańcuch startowy musi przetłumaczyć całe środowisko sprzętowe na format oczekiwany przez XNU.

### Krok 1: Łańcuch rozruchowy i środowisko wykonania (EL1)
1. **Primary & Secondary Bootloaders**:
   - `PBL` -> `XBL` (eXtensible Boot Loader) -> `ABL` (Android Boot Loader).
   - ABL weryfikuje nagłówek Android Boot v2 i ładuje obraz `boot.img` do pamięci RAM pod adres `0x80000000`.
2. **BootShim (AArch64)**:
   - Pierwsze 160 bajtów kodu to lekki asemblerowy BootShim.
   - BootShim kopiuje firmware UEFI (`SILICIUM_UEFI_willow.fd`) do bazy `0x5FC00000` (`FD_BASE`) oraz kontener `willow-ios-payload.bin` do bazy `0xF0000000` (`PAYLOAD_BASE`).
   - Następuje skok do punktu wejścia UEFI.
3. **Firmware Mu-Silicium UEFI (`willowPkg`)**:
   - Działa na rdzeniu 0 w trybie **EL1** (Exception Level 1 non-secure).
   - Inicjalizuje podstawowe kontrolery: pamięć LPDDR4x (3.55 GB widoczne), kontroler przerwań GICv3, kontroler zegarów GCC oraz magistralę SPMI PMIC.
   - Inicjalizuje kontroler wyświetlacza DSI i panel Novatek NT36672A, rezerwując bufor ramki pod adresem fizycznym `0x5C000000` (1080×2340 w formacie ARGB8888).
   - Z partycji ESP FAT16 (`cache`) ładuje binarkę `loader.efi` (`\EFI\BOOT\BOOTAA64.EFI`).

### Krok 2: Przygotowanie struktur Apple (`boot_args` i Apple Flattened Device Tree)
W pliku [xnuloader/loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c) realizowane są zadania, które w oryginalnych urządzeniach Apple wykonuje `iBoot`:
1. **Parsowanie i relokacja jądra Mach-O**:
   - Wyodrębnienie jądra `mach.development.bcm2837` z payloadu.
   - Odczyt nagłówków Mach-O ARM64 (`MH_MAGIC_64`): załadowanie segmentów `__TEXT` (kod), `__DATA` (dane), `__KLD` (symbole) do pamięci fizycznej w oknie `0x80000000 - 0xF0000000` (1792 MB, największy ciągły blok RAM w willow).
2. **Budowa struktury `boot_args`**:
   - `virtBase` = `0xFFFFFFF004000000ULL` (początek wirtualnej przestrzeni jądra).
   - `physBase` = `0x80000000ULL` (baza okna pamięci fizycznej).
   - `memSize` = rozmiar okna XNU.
   - `topOfKernelData` = fizyczny adres tuż za drzewem urządzeń i boot_args.
   - `video`:
     - `v_baseAddr` = `0x5C000000` (bufor ramki willow).
     - `v_width` = 1080, `v_height` = 2340, `v_rowBytes` = 4320, `v_depth` = 32.
     - `v_display` = `1` (logo Apple) lub `0` (verbose console `-v`).
   - `commandLine`: przekazanie linii poleceń (`cpus=8 osm=1 rpm=2 a610_mhz=745 gpu=1 fb_gpu=1 ...`).
3. **Synteza Apple Flattened Device Tree (FDT)**:
   - Węzeł `/chosen`: `boot-args`, `memory-map`, ziarno generatora losowego `random-seed`.
   - Węzeł `arm-io`: konfiguracja GICv3 (`gic-version = 3`), częstotliwości timerów (`CNTFRQ_EL0 = 19200000`).
   - Węzeł `product`: identyfikacja jako `iPhone10,3` (D22, iPhone X), skala ekranu `display-scale = 3` (@3x).
   - Węzeł `defaults`: wyłączenie watchdogów sprzętowych Apple (`wdt = 0`).

### Krok 3: Prawidłowy skok do jądra (`jump_to_kernel`)
Przed wejściem do jądra procesor musi przejść w czysty stan sprzętowy:
1. **Oczyszczenie pamięci podręcznej stosu (DC CVAC)**:
   - Stos UEFI w willow kończy się na `0x5ffce000..0x5ffcffff`.
   - Instrukcja `dc cvac` musi czyścić pamięć wyłącznie w dół od `sp` (`sp - 0x2000` do `sp`), zapobiegając uderzeniu w niezmapowaną stronę `0x5ffd0000`, co w przeszłości wywoływało Data Abort (`ESR 0x96000147`).
2. **Wyłączenie MMU i pamięci podręcznych**:
   ```assembly
   mrs x2, sctlr_el1
   bic x2, x2, #0x1        /* MMU wyłączone */
   bic x2, x2, #0x4        /* D-Cache wyłączone */
   bic x2, x2, #0x1000     /* I-Cache wyłączone */
   msr sctlr_el1, x2
   isb
   ic iallu                /* Inwalidacja I-Cache */
   dsb sy
   isb
   mov x0, %0              /* x0 = fizyczny adres boot_args */
   br %1                   /* Skok do punktu wejścia jądra */
   ```
3. XNU w procedurze `start_first_cpu` konfiguruje własne tablice stron TTBR0/TTBR1 z 48-bitową przestrzenią adresową, ustawia wektory wyjątków `VBAR_EL1`, włącza MMU i startuje podsystemy Mach/BSD.

### Krok 4: Niezbędne mechanizmy w jądrze dla układu Kryo 260
- **Emulacja LSE Atomics (`lse_emulate.c`)**: Procesory Kryo 260 (ARMv8.0) nie mają sprzętowych instrukcji atomowych FEAT_LSE wprowadzonych w ARMv8.1 (`ldadd`, `swp`, `cas`), których wymaga iOS 16. XNU przechwytuje pułapki `Undefined Instruction Trap` w EL1 i emuluje je za pomocą pętli `LDXR`/`STXR`.
- **Wielordzeniowość (PSCI)**: Wybudzanie rdzeni 1–7 realizowane jest za pomocą standardu ARM PSCI (`CPU_ON`). Rdzenie 0–3 należą do klastra Silver (MPIDR `0x0–0x3`), a 4–7 do klastra Gold (MPIDR `0x100–0x103`).

---

## 2. Jak przygotować i wdrożyć iOS 16.7 na Redmi Note 8T

Wersja **iOS 16.7** (np. `16.7.10`, kompilacja `20H350`) jest oficjalną wersją wydaną dla iPhone X (`iPhone10,3` / `iPhone10,6`). Dzięki zachowaniu architektury ABI i formatu pamięci podręcznej `dyld_shared_cache_arm64`, jest w pełni zgodna z naszym jądrem XNU.

### Krok A: Pobranie oficjalnego oprogramowania IPSW 16.7
Oficjalny pakiet oprogramowania dla iPhone X:
- **Plik**: `iPhone10,3,iPhone10,6_16.7.10_20H350_Restore.ipsw`
- **Pobieranie za pomocą skilla `blacktop/ipsw`**:
  ```bash
  ipsw download --device iPhone10,3 --version 16.7.10
  ```
- **Alternatywnie przez dedykowany skrypt `fetch-from-ipsw.py`**:
  Skrypt wykorzystuje żądania HTTP Range na serwerach CDN Apple, pobierając jedynie niezbędne pliki DMG bez ściągania całego archiwum 6.2 GB:
  1. Główny obraz Rootfs: `018-73251-042.dmg` (lub największy plik DMG w IPSW, ~5.2 GB).
  2. Cryptex OS: `cryptex-system-arm64e.dmg`.
  3. Cryptex App: `cryptex-app-arm64e.dmg`.

### Krok B: Modyfikacje i przygotowanie sysroot (`hackios-xnu-userland`)
Zgodnie z procedurą w [willow-hackios-userland/userland/build.sh:725-845](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/build.sh#L725-L845):

1. **Struktura katalogów i montowania**:
   - Utworzenie punktu montowania `/System/Volumes/iOS`.
   - Podpięcie OS Cryptex pod `/System/Cryptexes/OS` (tam znajduje się `dyld_shared_cache_arm64`).
   - Podpięcie App Cryptex pod `/System/Cryptexes/App` (aplikacje Safari, WebKit, MobileStore).
2. **Podmiana demona startowego `/sbin/launchd`**:
   - Oryginalny `/sbin/launchd` sprawdza integralność podpisów Apple i sealed snapshot APFS.
   - Zastępujemy go binarką `stage0` (skompilowaną z `src/stage0.c`):
     ```bash
     mv sysroot/sbin/launchd sysroot/sbin/launchd.ios
     cp obj/stage0 sysroot/sbin/launchd
     ```
   - `stage0` wykonuje wczesny montaż woluminów, po czym uruchamia `launchd.ios -s`.
3. **Odchudzenie demonów rozruchowych (`LaunchDaemons`)**:
   - iOS 16 zawiera ponad 500 demonów tła (usługi Apple ID, iCloud, diagnostyka, telemetria), które na sprzęcie innym niż Apple wpadają w pętlę błędów i zawieszają system.
   - W [userland/build.sh:740](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/build.sh#L740) usuwamy domyślny katalog i podpinamy dowiązanie symboliczne:
     ```bash
     rm -rf sysroot/System/Library/LaunchDaemons
     ln -s /redwood/LaunchDaemons sysroot/System/Library/LaunchDaemons
     ```
   - Pozostawiamy jedynie ~30 kluczowych procesów: `launchd`, `syslogd`, `notifyd`, `powerd`, `fseventsd`, `backboardd`, `SpringBoard`.
4. **Wstrzyknięcie sterowników grafiki i bibliotek wspomagających**:
   - Wstrzyknięcie `RedwoodMetal.bundle` do `/System/Library/Extensions/RedwoodMetal.bundle`.
   - Podpięcie sterownika audio `RedwoodAudio.driver` do `/System/Library/Audio/Plug-Ins/HAL/`.
   - Wstrzyknięcie łatki turnip / freedreno OpenGL ES (`Mesa`) przez mechanizm `DYLD_INSERT_LIBRARIES`, przekierowujący wywołania CoreAnimation na procesor graficzny Adreno 610.

### Krok C: Budowa kompresowanego kontenera APFS (`system.apfs`)
iOS 16 wymaga systemu plików APFS z obsługą kompresji w atrybutach rozszerzonych:
- Uruchomienie narzędzia `tools/apfs/mkapfs.py`:
  ```bash
  python3 tools/apfs/mkapfs.py -z -o system.apfs \
      System=sysroot,manifest=ios167/system.manifest \
      OS=sysroot/System/Cryptexes/OS \
      App=sysroot/System/Cryptexes/App
  ```
- **Flaga `-z` (kompresja strumieniowa zlib)**:
  Kompresuje pliki wewnątrz kontenera APFS w ten sam sposób, w jaki robi to Apple na partycji systemowej.
  Dzięki temu **5.4 GB** danych userlandu iOS 16.7 mieści się w pliku o rozmiarze zaledwie **~2.45 GB**.

### Krok D: Wdrożenie na pamięć eMMC telefonu (Partycja `system`)
W Redmi Note 8T partycja systemowa Androida (`/dev/block/by-name/system` / `mmcblk0p86`) ma rozmiar **4.5 GB** (4 718 592 bloków = 4 831 838 208 bajtów):
1. Podłączenie telefonu w trybie OrangeFox Recovery (gdzie mamy root ADB).
2. Przesłanie i bezpośredni zapis blokowy:
   ```bash
   adb push system.apfs /tmp/system.apfs
   adb shell "dd if=/tmp/system.apfs of=/dev/block/by-name/system bs=4M; sync"
   ```
3. Weryfikacja: pierwsze bajty partycji `system` muszą zawierać nagłówek kontenera APFS: `NXSB` (`0x4253584E`).

---

## 3. Rekomendowane pomoce i skille z ekosystemu (`/find-skills`)

W trakcie badania rynku skilli agentowych zidentyfikowaliśmy trzy wyspecjalizowane narzędzia:

1. **`blacktop/ipsw-skill@ipsw`** (415 instalacji, [skills.sh/blacktop/ipsw-skill/ipsw](https://skills.sh/blacktop/ipsw-skill/ipsw)):
   - **Do czego służy**: Kompletne środowisko CLI do inspekcji firmware'u Apple IPSW.
   - **Funkcje**: Automatyczna ekstrakcja rootfs DMG, dekodowanie i wyodrębnianie plików Cryptex, ekstrakcja bibliotek z `dyld_shared_cache`, dekompilacja sygnatur Mach-O i symboli kernelcache.
2. **`gaelic-ghost/socket@research-apple-kernel-boot-and-firmware`** ([skills.sh/gaelic-ghost/socket/research-apple-kernel-boot-and-firmware](https://skills.sh/gaelic-ghost/socket/research-apple-kernel-boot-and-firmware)):
   - Narzędzie do analizy niskopoziomowej jądra XNU, formatów `boot_args`, nagłówków iBoot oraz translacji drzewa urządzeń Apple FDT.
3. **`lakr233/vphone-cli@kernel-analysis-vphone600`** ([skills.sh/lakr233/vphone-cli/kernel-analysis-vphone600](https://skills.sh/lakr233/vphone-cli/kernel-analysis-vphone600)):
   - Wirtualizacja iOS/Darwin na architekturze ARM64, ułatwiająca testowanie i weryfikację zachowania `stage0` i `launchd` przed flashowaniem na fizyczny telefon.

---

## 4. Podsumowanie ścieżki wdrożenia iOS 16.7
1. Użycie `blacktop/ipsw` lub `fetch-from-ipsw.py` do pobrania Rootfs i Cryptexów z kompilacji `16.7.10 20H350`.
2. Przygotowanie `sysroot` z wstrzyknięciem `stage0` jako `/sbin/launchd` oraz odchudzoną listą `LaunchDaemons`.
3. Zbudowanie skompresowanego obrazu `system.apfs` (2.45 GB) przy użyciu `mkapfs.py -z`.
4. Wgranie `system.apfs` do partycji `system` w telefonie.
5. Uruchomienie za pomocą naszego zaktualizowanego `loader.efi` z menu bootowania i odblokowanym taktowaniem GPU/CPU.
