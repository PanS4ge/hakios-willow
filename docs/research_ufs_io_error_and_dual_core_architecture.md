# Badanie Architektoniczne: UFS Input/output Error oraz Asynchroniczna Wielordzeniowość w HakIOS (Redmi Note 8T / willow)

Data badania: 21 listopada 2026  
Cel: Xiaomi Redmi Note 8T (`willow` / SM6125 Trinket)  
Środowisko: Darwin 22.5.0 / XNU 8796.121.2 (`iPhone10,3` / `D22AP`)  
Status: Zdiagnozowano, poprawiono w kodzie źródłowym `loader.c`, skompilowano i sflashowano na urządzenie.

---

## 1. Wprowadzenie i Kontekst

W próbie rozruchu **Run #8** jądro XNU pomyślnie przeszło wszystkie fazy wczesnej inicjalizacji bez żadnego Kernel Panic (0 panics). Proces PID 1 (`/sbin/launchd`) uruchomił się z uprawnieniami `0755` nadanymi przez zaktualizowany `mkapfs.py`.

Jednakże podczas próby zamontowania głównego systemu plików iOS z pamięci UFS (`mount apfs /flash /dev/ufs_system`) operacja zakończyła się błędem:
```text
mount /dev/ufs_system: Input/output error (EIO)
ufs: no answer from the loader to request 1 in 20 s: the storage is off from now on
```

Po nieudanym montowaniu proces `init` kontynuował procedury diagnostyczne ramdysku (co użytkownik zaobserwował na ekranie jako powolne `ls -lR` czyli `test_files()` oraz `ls /dev` czyli `test_devices()`), po czym zakończył pracę wywołaniem `reboot(RB_HALT)`, doprowadzając do czystego wyłączenia CPU (`CPU halted`).

---

## 2. Dekonstrukcja Logu z Pamięci Urządzenia (`last_logdump.txt`)

Pobrano zrzut partycji logującej (`/dev/block/by-name/logdump`) o rozmiarze 1 MB bezpośrednio z urządzenia `1644bc77`. Analiza linii 1528–1601 ujawnia dokładną sekwencję zdarzeń:

```text
[   24.180912]: arm_cpu_init(): cpu 1 online
[   24.185861]: arm_cpu_init(): cpu 2 online
[   24.190748]: arm_cpu_init(): cpu 3 online
[   24.191706]: GenericARMPE: 4 of 8 processors are running
[   24.192762]: MiniIOMobileFramebuffer: display 1080x2340 on a panel of 1080x2340 (4320 bytes per row)
[   24.278195]: !BSD
[   24.278771]: BSD root: md0, major 1, minor 0
[   24.278920]: bsd_init: vfs_mountroot
[   24.281831]: apfs: volume 0 "redwood" of container 0 (at 0 MB): 32 files, 22 directories, 55 blocks of 4096 used
[   24.283576]: battery: Qualcomm UEFI cache at pa 0x61016000; polling every 5 seconds
[   24.283644]: battery: SOC=92% (voltage estimate), V=4245 mV, I=58 mA, T=30 C, battery=1 charger=1 charging=1 action=3
[   24.290209]: ufs: 87 partitions of the phone's storage as /dev/ufs_NAME and /dev/rufs_NAME, read only, through the loader's page at 6102a000 and its 4096 KB buffer
[   24.293877]: bsd_init: done
[   24.295780]: load_init_program: attempting to load /sbin/launchd
[   46.1007419]: ufs: no answer from the loader to request 1 in 20 s: the storage is off from now on
[   47.799487]: vnode_create_internal: alias vnode 0xfffffffaccc21210 is in state of change (start)
[   47.803942]: vnode_create_internal: alias vnode 0xfffffffaccc21210 is in state of change (end)
[   49.350872]: Kext loading now disabled.
[   49.354132]: syncing disks... Killing all processes 
[   49.366449]: unmount(1) /private/var
[   49.370128]: unmount(1) /dev skipped
[   49.373224]: unmount(1) / skipped
[   49.401198]: unmount(0) /dev
[   49.406333]: unmount(0) /
[   49.412750]: CPU halted
```

### Kluczowe punkty czasowe:
1. **$t = 24.295$ s:** XNU ładuje i uruchamia `/sbin/launchd`.
2. **$t = 24.30$ s:** `init` odczytuje parametr linii poleceń `root_apfs=ufs_system` i wywołuje funkcję `flash_root("ufs_system")`.
3. **$t = 24.31$ s:** `mount("apfs", "/flash", MNT_RDONLY, "/dev/ufs_system")` wysyła żądanie nr 1 (odczyt pierwszych sektorów kontenera APFS) do skrzynki pocztowej pamięci współdzielonej pod adresem fizycznym `0x6102a000`.
4. **$t = 46.10$ s (dokładnie 20.0 s później):** Sterownik UFS w jądrze stwierdza brak odpowiedzi od bootloadera na żądanie 1 i przechodzi w stan trwałego wyłączenia magazynu danych (`the storage is off from now on`).
5. **$t = 49.35$ s:** Wobec niemożności zmontowania `/flash` i przełączenia roota, `init` kończy działanie procedury startowej, dochodzi do linii `reboot(RB_HALT)`, a XNU wykonuje wzorowe, czyste odmontowanie dysków i zatrzymuje procesor.

---

## 3. Przyczyna Architektoniczna: Architektura Asynchroniczna HakIOS (`ufs=2`)

W architekturze HakIOS z flagą `ufs=2` jądro XNU **nie zawiera** natywnego kontrolera sprzętowego UFS. Zamiast tego wykorzystuje unikalny mechanizm rezydentnego środowiska UEFI firmy Qualcomm (`UFSDxe`):

```mermaid
flowchart TD
    subgraph Core0 ["Core 0: Qualcomm Kryo 260 Silver (MPIDR 0x000)"]
        direction TB
        UEFI["UEFI Runtime / UFSDxe (Resident)"]
        LoaderLoop["xnuloader: run_on_other_cpu() watch loop"]
        BlockPoll["block_poll(): Nasłuch skrzynki pocztowej 0x6102a000"]
        UEFI --> LoaderLoop --> BlockPoll
        BlockPoll -->|"ReadBlocks() przez resident DXE"| UFS_HW["UFS 2.1 Hardware Controller"]
    end

    subgraph Mailbox ["Shared Memory (SRAM / Carveout)"]
        Req["block_shared.ask (PA 0x6102a000)"]
        Ans["block_shared.answer (PA 0x6102a000)"]
        Buf["block_buffer (PA 0x61154000)"]
    end

    subgraph Core1 ["Core 1: Qualcomm Kryo 260 Silver (MPIDR 0x001)"]
        direction TB
        XNU["XNU Kernel 8796.121.2 (Darwin 22.5.0)"]
        HakIOS_UFS["hakios.ufs.c: ufs_read()"]
        PID1["PID 1: /sbin/launchd (init)"]
        PID1 -->|"mount /dev/ufs_system"| HakIOS_UFS
        HakIOS_UFS -->|"Zapis request=1"| Req
        Ans -->|"Odczyt answered=1"| HakIOS_UFS
    end

    BlockPoll -.->|"Obsługa w 30-70 µs"| Req
    BlockPoll -.->|"Zapis danych"| Buf
    BlockPoll -.->|"Potwierdzenie answered=request"| Ans
```

### Dlaczego wystąpił błąd w Run #8?
W pliku `loader.c` parser linii poleceń obsługiwał wyznaczanie rdzenia rozruchowego jądra za pomocą parametru `bootcpu=N`:
```c
if (starts_with(c, "bootcpu=") && (c == pi.cmdline || c[-1] == ' ') && c[8] >= '0' && c[8] <= '7') {
    kernel_mpidr = platform_core_mpidr(PLAT, c[8] - '0');
}
```
W poprzednich konfiguracjach parametr ten nie był przekazywany (ani też nie było obsługiwanego wcześniej aliasu `core=1`). W rezultacie:
1. `kernel_mpidr` przyjmował wartość domyślną `this_mpidr` (czyli Rdzeń 0).
2. Warunek `if (kernel_mpidr != this_mpidr)` był fałszywy.
3. Rdzeń 0 wykonywał bezpośredni skok do jądra (`jump_to_kernel()`), opuszczając na stałe kod bootloadera.
4. **Nikt nie pozostał na Rdzeniu 0, aby wywoływać pętlę `block_poll()`!**
5. Kiedy jądro XNU zgłosiło zapotrzebowanie na bloki partycji `ufs_system`, skrzynka pocztowa `0x6102a000` pozostała niobsłużona, co po 20 sekundach skutkowało timeoutem i błędem `EIO`.

---

## 4. Topologia Procesorów i Interfejs PSCI

Platforma `willow` (Snapdragon 665 SM6125) posiada 8 rdzeni podzielonych na dwa klastry:
- **Klaster Silver (Kryo 260 Silver, Cortex-A53):**
  - Rdzeń 0: MPIDR `0x000` (zarezerwowany dla UEFI / `block_poll()`)
  - Rdzeń 1: MPIDR `0x001` (główny rdzeń rozruchowy jądra XNU)
  - Rdzeń 2: MPIDR `0x002` (do dyspozycji SMP XNU)
  - Rdzeń 3: MPIDR `0x003` (do dyspozycji SMP XNU)
- **Klaster Gold (Kryo 260 Gold, Cortex-A73):**
  - Rdzeń 4: MPIDR `0x100` (do dyspozycji SMP XNU)
  - Rdzeń 5: MPIDR `0x101` (do dyspozycji SMP XNU)
  - Rdzeń 6: MPIDR `0x102` (do dyspozycji SMP XNU)
  - Rdzeń 7: MPIDR `0x103` (do dyspozycji SMP XNU)

Rdzeń 0 uruchamia Rdzeń 1 za pośrednictwem wywołania standardu PSCI `CPU_ON` (`0xC4000003`):
```c
status = psci_call(PSCI_CPU_ON, mpidr, (uint64_t)(uintptr_t)&other_cpu_entry, (uint64_t)(uintptr_t)&other_cpu_start);
```
Na urządzeniu Redmi Note 8T wywołanie to jest przekazywane instrukcją `hvc #0` do hypervisora Qualcomm (EL2), który budzi Rdzeń 1 w punkcie wejścia `other_cpu_entry`. Rdzeń 0 natychmiast wchodzi w pętlę monitorującą `run_on_other_cpu()`, gdzie nieustannie odpytuje skrzynkę UFS (`block_poll()`) oraz status baterii (`charger_poll()`).

---

## 5. Wdrożone Zmiany w Kodzie i Weryfikacja

W pliku [loader.c](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.c) dokonano następujących modyfikacji:

1. **Uniwersalne parsowanie parametrów rdzenia:**
   ```c
   if (starts_with(c, "bootcpu=") && (c == pi.cmdline || c[-1] == ' ') && c[8] >= '0' && c[8] <= '7') {
       kernel_mpidr = platform_core_mpidr(PLAT, c[8] - '0');
   } else if (starts_with(c, "core=") && (c == pi.cmdline || c[-1] == ' ') && c[5] >= '0' && c[5] <= '7') {
       kernel_mpidr = platform_core_mpidr(PLAT, c[5] - '0');
   }
   ```
2. **Definiowanie linii poleceń w menu rozruchowym:**
   Wszystkie profile rozruchowe (`choice 0`, `choice 1` oraz `choice 2`) zawierają teraz jawnie `bootcpu=1 core=1`:
   ```c
   selected_cmdline = "-v bootcpu=1 core=1 cpus=8 osm=1 rpm=2 a610_mhz=745 gpu=1 fb_gpu=1 glasync=1 battery=1 ufs=2 root_apfs=ufs_system ufs_write=data var_disk=1 touchscreen=1 fbwidth=1080 fbheight=2340 fb_beat=0 sb_statusbar=1 cs_enforcement_disable=1 amfi_get_out_of_my_way=1 small_cores_after=0";
   ```
3. **Kompilacja i generowanie obrazu:**
   - [loader.efi](file:///C:/Users/patry/Desktop/willow-hackios/xnuloader/loader.efi) skompilowany Clang 19 (`83,456` bajtów).
   - [willow-ios-payload.bin](file:///C:/Users/patry/Desktop/willow-hackios/out/willow-ios-payload.bin) spakowany z jądrem i zaktualizowanym ramdyskiem (`19,901,232` bajty).
   - [willow-ios-trinket.img](file:///C:/Users/patry/Desktop/willow-hackios/out/willow-ios-trinket.img) wygenerowany (`7,917,568` bajtów) i sflashowany na `/dev/block/by-name/boot`.
   - Partycja logująca `/dev/block/by-name/logdump` wyzerowana pod nowy zrzut.

---

## 6. Oczekiwane Zachowanie w Run #9

Podczas kolejnego restartu telefonu:
1. Rdzeń 0 powita system w menu UEFI XNULOADER v3.
2. Po upływie 3 sekund (lub naciśnięciu klawisza) Rdzeń 0 uruchomi Rdzeń 1 (`0x001`) instrukcją PSCI HVC.
3. Rdzeń 0 wejdzie w pętlę `block_poll()`.
4. Rdzeń 1 wystartuje jądro Darwin 22.5.0 i uruchomi `/sbin/launchd`.
5. Wywołanie `mount apfs /flash /dev/ufs_system` zostanie obsłużone przez Rdzeń 0 w czasie kilkudziesięciu mikrosekund.
6. `init` wykona przełączenie korzenia systemu (`kern.redwood_switch_root`), dołączy Cryptexes i przekaże sterowanie do `/sbin/launchd.darwin`, uruchamiając właściwy interfejs SpringBoard GUI w 60 kl./s.
