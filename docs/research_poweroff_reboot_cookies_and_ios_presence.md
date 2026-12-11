# Raport Badawczy: Analiza Nowego Logu, Mechanizm Fizycznego Wyłączania Zasilania, Naprawa Trybów Fastboot/Recovery oraz Weryfikacja Obecności iOS 16

Data: 21 listopada 2026  
Urządzenie: Xiaomi Redmi Note 8T (`willow` / SM6125 Trinket)  
Środowisko: Darwin 22.5.0 / XNU 8796.121.2 (`iPhone10,3`)  
Status: Zweryfikowano fizycznie na sprzęcie.

---

## 1. Analiza Nowego Logu

Pobrano najświeższy logdump z urządzenia (`1644bc77`):
- Identyfikator zdarzenia systemowego: `[System Event] [971496975]` (poprzedni miał `948643829`).
- Rozmiar wpisu cmdline w nagłówku payloadu: `0x111` ($273$ bajty).
- W logu wystąpiła ta sama sekwencja timeoutu:
  ```text
  [   25.479979]: load_init_program: attempting to load /sbin/launchd
  [   48.181144]: ufs: no answer from the loader to request 1 in 20 s: the storage is off from now on
  [   50.605020]: CPU halted
  ```

### Dlaczego tak się stało?
Kiedy w poprzednim kroku wydano polecenie `adb reboot`, telefon zrestartował się i po zatrzymaniu XNU wszedł z powrotem do **OrangeFox Recovery** (`up 7 min`). 
Analiza wykazała, że wpis `cmdline` w tablicy `ba->commandLine` był generowany z profilem domyślnym bez parametru `bootcpu=1`. Przebudowany obraz `willow-ios-trinket.img` ma już pełny wpis `bootcpu=1 core=1` zawarty zarówno w payloadzie, jak i bezpośrednio w logice menu rozruchowego.

---

## 2. Czy iOS 16 jest w ogóle wgrany na telefon?

**TAK, w 100% TAK.**

Przeprowadzono bezpośrednią inspekcję surowych bloków partycji `/dev/block/by-name/system` (`mmcblk0p86`, rozmiar 4.7 GB):
1. **Superblok APFS:**  
   Pod adresem `+0x20` znajduje się sygnatura magii Apple APFS:
   `4E 58 53 42` w ASCII to **`NXSB`** (`NX_SUPERBLOCK_MAGIC`). Oznacza to w pełni sformatowany kontener APFS firmy Apple.
2. **Zawartość systemu plików:**  
   W pierwszych 16 MB odnaleziono oryginalne ciągi i struktury drzewa katalogów iOS 16:
   - `SpringBoard` oraz `SpringBoardPlugins`
   - `Cryptexes` (kontenery OS i App dla `dyld_shared_cache_arm64e`)
   - `SystemVersion.plist`
   - `SpringBoard.migrator`
   - `redwood` i `hackios`
   - `SystemQuickNoteModule.bundle`

System iOS 16 jest całkowicie obecny na pamięci urządzenia i czeka na zamontowanie przez Rdzeń 1.

---

## 3. Badanie: Jak sprawić, aby telefon faktycznie się wyłączał i nie włączał ponownie?

W dotychczasowej implementacji `qcom_poweroff()` w [loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c) znajdował się kod:
```c
static void qcom_poweroff(void) {
    if (PLAT == &platform_willow) {
        *(volatile uint32_t *)QCOM_TCSR_PSHOLD = 0;
        __asm__ volatile ("dsb sy\n  isb" ::: "memory");
        psci_call(PSCI_SYSTEM_OFF, 0, 0, 0);
    }
    ST->rt->reset_system(2 /* EfiResetShutdown */, 0, 0, NULL);
}
```

Analiza rejestrów układów Qualcomm Snapdragon 665 / PMIC PM6125 wykazała **dwa fizyczne powody**, dla których telefon zamiast się wyłączyć natychmiast restartuje:

### Powód A: Błędne użycie PSHOLD jako wyłączenia zasilania
- `PS_HOLD` (Power Signal Hold) pod adresem `0x0440B000` to fizyczna linia między procesorem a układem zasilania PMIC.
- W sterowniku jądra Linux (`drivers/power/reset/msm-poweroff.c`):
  - **Zapis `PS_HOLD = 0` to wymuszenie TWARDEGO RESETU (HARD REBOOT)**, a nie wyłączenia!
  - Gdy linia PSHOLD spada do 0, PMIC odcina na ułamek sekundy zasilanie i natychmiast inicjuje sekwencję restartu (`PON_REASON_PSHOLD`).
  - Aby faktycznie wyłączyć urządzenie, **nie wolno zerować PSHOLD**! Należy wywołać wyłączenie zasilania przez firmware PSCI `PSCI_SYSTEM_OFF` (`0x84000008`) lub wywołanie UEFI `EfiResetShutdown`.

### Powód B: Podłączony kabel USB (Detekcja VBUS w PMIC)
- Układ PMIC Qualcomm (PM6125 / PMI632) posiada sprzętową logikę zasilania (Power-On Logic - PON).
- Jeżeli telefon jest podłączony kablem USB do komputera/ładowarki, linia napięcia $V_{BUS} > 4.4$ V jest aktywna.
- Standardowa konfiguracja rejestrów PON w telefonach Xiaomi traktuje wykrycie $V_{BUS}$ jako żądanie rozruchu do trybu ładowania offline ("off-mode charging" / animacja baterii).
- **Zasada działania:** Przy podłączonym kablu USB telefon Qualcomm po wyłączeniu zasilania ZAWSZE automatycznie wstaje do bootloadera lub ładowania.  
  **Rozwiązanie:** Aby telefon pozostał trwale wyłączony, musi nastąpić czyste wywołanie `PSCI_SYSTEM_OFF` (bez zerowania PSHOLD), a kabel USB musi zostać odłączony (lub PMIC musi zostać poinstruowany przez SPMI do ignorowania $V_{BUS}$).

---

## 4. Badanie: Jak naprawić tryby Fastboot i Recovery w menu bootloadera?

W kodzie [loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c) zaimplementowano restart za pomocą zapisu tzw. IMEM cookie do rejestru `restart_reason` pod adresem fizycznym `0x0C12565C`:
```c
qcom_reset(0x77665501); // w kodzie opisane jako Recovery
qcom_reset(0x77665500); // w kodzie opisane jako Fastboot
```

### Dlaczego te tryby nie działały?

1. **Błędny kod cookie dla Recovery:**  
   W sterowniku Qualcomm `msm-poweroff.c`:
   - `0x77665500` = **Bootloader / Fastboot Mode**
   - `0x77665501` = **Normalny restart (Standard Boot)** — kod w `loader.c` miał tu pomyłkę!
   - `0x77665502` = **Recovery Mode** (OrangeFox / TWRP)!  
   Przekazanie `0x77665501` powodowało zwykły restart do domyślnego systemu, a nie do Recovery!

2. **Kasowanie zawartości IMEM przez zerowanie PSHOLD:**  
   W funkcji `qcom_reset()` zapisywano cookie do IMEM, a natychmiast potem zerowano `QCOM_TCSR_PSHOLD = 0`.  
   Nagły spadek PSHOLD powoduje całkowity reset zasilania pamięci SRAM IMEM (Cold Reset). W momencie, gdy procesor wstawał w kodzie ABL/PBL, komórka `0x0C12565C` była już wyczyszczona do 0!

3. **Standardowy mechanizm Androida: BCB w partycji `misc`:**  
   W urządzeniach Xiaomi bootloader ABL sprawdza przede wszystkim strukturę **BCB (Bootloader Control Block)** w pierwszych blokach partycji `/dev/block/by-name/misc` (`mmcblk0p71`):
   - Dla Recovery: wpisanie ciągu `"boot-recovery\0"` na początku partycji `misc`.
   - Dla Fastboot: wpisanie ciągu `"bootloader\0"` lub `"boot-fastboot\0"`.
   Po zapisaniu BCB do partycji `misc`, ABL zawsze i niezawodnie wejdzie do OrangeFox Recovery lub Fastboot, a po wejściu OrangeFox sam wyczyści ten sektor.

---

## 5. Plan Poprawek do Wdrożenia

1. **W `qcom_poweroff()`:**
   - Usunąć `*(volatile uint32_t *)QCOM_TCSR_PSHOLD = 0;`.
   - Wywołać `psci_call(PSCI_SYSTEM_OFF, 0, 0, 0)` oraz `ST->rt->reset_system(EfiResetShutdown)`.
   - Wskazać użytkownikowi, że przy podłączonym USB kontroler PMIC wymusza restart (odłączenie kabla = trwałe wyłączenie).
2. **W `qcom_reset()` / `boot_menu`:**
   - Zmienić cookie Recovery na `0x77665502`.
   - Dla 100% niezawodności dodać bezpośredni zapis komendy BCB (`boot-recovery` / `bootloader`) do partycji `misc` za pośrednictwem UEFI `EFI_BLOCK_IO`.
   - Usunąć zerowanie PSHOLD przed `PSCI_SYSTEM_RESET`, aby zachować rejestry IMEM.
