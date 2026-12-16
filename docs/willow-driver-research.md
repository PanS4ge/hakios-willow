# Sterowniki dla willow: research i plan (2026-12-10)

Redmi Note 8T (willow, SM6125 „trinket”, PM6125 + PMI632), HackiOS (XNU 8796 + iOS 16.5).
Tylko research: nic tu nie zmienia kodu jądra ani loadera, telefonu nikt nie dotykał.

Skróty: **DT willow** to zrzut `out/collect/willow-dt.txt` (żywe drzewo urządzeń telefonu),
**dmesg OF** to `out/collect/dmesg.txt` (OrangeFox, jądro downstream 4.14). **ginkgo-ML** to
projekt [Huabin1010/ginkgo-mainline-linux](https://github.com/Huabin1010/ginkgo-mainline-linux)
(mainline Linux 7.0 na Redmi Note 8, ten sam SoC). Szacunki pracy podaję w sesjach, jak
w `PLAN-gold-gpu-aparat.md`.

---

## 0. Najważniejsze wnioski

1. **Modem już startuje** (`mss_step=1…11` w `redwood_mss.c`). Zadanie z opisu („najpierw start
   modemu”) jest więc zrobione. Wi-Fi blokuje jedna rzecz: domena `msm/modem/wlan_pd` wstaje,
   a 1,6 ms później asercja `platform_main.c:platform_main_task:230`.
2. **Jest działający wzorzec na tym samym SoC.** ginkgo-ML ma Wi-Fi WCN3990 na `ath10k_snoc`
   z firmware tego telefonu (`WLAN.HL.3.0.2-00656`): skan, WPA2, 5 GHz VHT80, 292,5 Mbit/s.
   Opis z listą pułapek:
   [ginkgo-wifi-complete-2026-08-18.md](https://github.com/Huabin1010/ginkgo-mainline-linux/blob/HEAD/docs/ginkgo-wifi-complete-2026-08-18.md).
   Willow to ginkgo plus NFC (seria [Add Redmi Note 8T](https://patchew.org/linux/20260112-xiaomi-willow-v1-0-8e4476897638@mainlining.org/)),
   a board-id w DT willow (`<0x22 0x0>`) jest taki sam jak w ich wydaniu.
3. **Droga do Wi-Fi jest jasna.** Linuksowy ath10k (licencja ISC) kompilowany bez zmian na tej
   samej warstwie LinuxKPI, na której redwood ma ath11k (`tools/mk-ath11k.sh`, `wifi/lx`).
   FreeBSD robi to samo z ath10k, na tym samym Linuksie 7.0. Do tego trzeba dopisać 6–8 poprawek
   dla firmware HL.3.x, opisanych w ginkgo-ML (sam kod źródłowy ich jądra nie jest publiczny).
   **Strona iOS (wifid, Ustawienia, łączenie) jest gotowa w redwood** i na POCO działała:
   „join from Settings, Safari over Wi-Fi, 55–90 Mbit/s”.
4. **App Store: uczciwie.** Nawet na redwood z działającym Wi-Fi „App Store content and Apple ID
   sign-in” nie działa (brak Secure Enclave, `fairplayd` kończy pracę;
   `docs/hackios-upstream-README.md`, `docs/appstore-cannot-connect.png`). Wi-Fi da internet
   (Safari, aplikacje z siecią), ale nie odblokuje App Store. To osobny problem.
5. **Internet wcześniej:** USB CDC-NCM (`usb=9`) plus udostępnianie połączenia w Windows,
   jak w sekcji 6 planu. To mniej pracy niż Wi-Fi.
6. **Szybkie, tanie zadania:** wibracja (jeden peryferal PMIC, 4 rejestry) i jasność (KTD3136
   po I2C albo PWM z PM6125). Bluetooth nie zależy od modemu, ale strona iOS jest niepewna.
   Kamera i czujniki to duże projekty.

---

## 1. Źródła

| Źródło | Co daje | Licencja (do czytania) |
|---|---|---|
| DT willow, dmesg OF (lokalnie) | adresy, przerwania, zasilania, SID SMMU, części (KTD3137, wibrator LDO, sensory) | dane telefonu |
| [ginkgo-mainline-linux](https://github.com/Huabin1010/ginkgo-mainline-linux): [Wi-Fi](https://github.com/Huabin1010/ginkgo-mainline-linux/blob/HEAD/docs/ginkgo-wifi-complete-2026-08-18.md), [ktd3136.c](https://github.com/Huabin1010/ginkgo-mainline-linux/blob/HEAD/overlays/linux/drivers/video/backlight/ktd3136.c), [issue #1](https://github.com/Huabin1010/ginkgo-mainline-linux/issues/1) | działające Wi-Fi na SM6125, pułapki HL.3.0.2, sterownik podświetlenia | GPL (opis i kod jako wiedza) |
| Linux mainline: [ath10k/snoc.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/net/wireless/ath/ath10k/snoc.c), [ath10k/qmi.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/net/wireless/ath/ath10k/qmi.c) | sterownik WCN3990, kolejność WLFW | **ISC**: można kompilować jak ath11k |
| [sm6115.dtsi](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/boot/dts/qcom/sm6115.dtsi), [sm6115p-lenovo-j606f.dts](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/boot/dts/qcom/sm6115p-lenovo-j606f.dts), [sm6125.dtsi](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/boot/dts/qcom/sm6125.dtsi) | najbliższy krewny z Wi-Fi w mainline (SM6115); SM6125 w mainline nie ma ani MPSS, ani Wi-Fi | BSD-3 |
| [qcom_pd_mapper.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/soc/qcom/qcom_pd_mapper.c) | tablice domen PD (lokator usług, 0x40) | GPL |
| [qcom,scm.h (VMID)](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/include/dt-bindings/firmware/qcom,scm.h) | HLOS 0x3, MSS_MSA 0xF, WLAN 0x18, WLAN_CE 0x19, NAV 0x2B | GPL/BSD |
| Downstream Xiaomi [ginkgo-q-oss `icnss.c`](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/ginkgo-q-oss/drivers/soc/qcom/icnss.c) | jak robi to Android: kolejność WLFW, uprawnienia MSA | GPL |
| Downstream [`leds-qpnp-vibrator-ldo.c`](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/ginkgo-q-oss/drivers/leds/leds-qpnp-vibrator-ldo.c), mainline [pm8xxx-vibrator.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/input/misc/pm8xxx-vibrator.c) | rejestry wibratora PMI632 | GPL |
| Mainline [hci_qca.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/bluetooth/hci_qca.c), [btqca.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/bluetooth/btqca.c) | sekwencja BT WCN3990 | GPL |
| Mainline [camss.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/media/platform/qcom/camss/camss.c) (SDM660), [sdm630.dtsi](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/boot/dts/qcom/sdm630.dtsi) | rejestry CSIPHY/CSID/ISPIF/VFE 4.8, ten sam układ co trinket | GPL |
| [proprietary-files.txt ginkgo](https://github.com/cbendot/android_device_xiaomi_ginkgo) | nazwy bibliotek sensorów kamery, konfiguracje SSC | lista nazw |
| [FreeBSD athk](https://cgit.freebsd.org/src/log/sys/contrib/dev/athk), [ath10k(4)](https://cgit-dev.freebsd.org/src/plain/share/man/man4/ath10k.4) | ath10k na LinuxKPI, Linux 7.0 | ISC/BSD |
| [ath10k HL.3.2 quiet mode](https://ratatoskr.run/linux-wireless/2026/03/15793732/t), [sdm660-mainline #75](https://github.com/sdm660-mainline/linux/issues/75), [#243](https://github.com/sdm660-mainline/linux/issues/243) | inne przypadki asercji `wlan_process` | — |
| [libssc docs](https://sources.debian.org/src/libssc/0.3.0-1/docs/Qualcomm-Sensorcore-Docs.md), [iio-sensor-proxy MR 381](https://gitlab.freedesktop.org/hadess/iio-sensor-proxy/-/merge_requests/381) | protokół SSC (QMI + protobuf) | LGPL/GPL |
| [InternalBlue ios.md](https://github.com/seemoo-lab/internalblue/blob/master/doc/ios.md), [The Apple Wiki: Bluetooth](https://theapplewiki.com/wiki/Bluetooth) | transport BT w iPhone'ach (UART do iPhone X/8, PCIe od Xs), BlueTool | — |
| [postmarketOS: willow](https://wiki.postmarketos.org/wiki/Xiaomi_Redmi_Note_8T_(xiaomi-willow)), [ginkgo](https://wiki.postmarketos.org/wiki/Xiaomi_Redmi_Note_8_(xiaomi-ginkgo)) | Wi-Fi i BT oznaczone jako niedziałające | — |

Kod redwood w repo: `redwood_mss.c` (modem, GLINK, QRTR, lokator, RMTFS, TFTP, servreg),
`redwood_qmi.c` (pomocnicze funkcje QMI o interfejsie linuksowym), `wifi/lx/*` + `redwood_lx.c`
(LinuxKPI, stacja 802.11, WPA2), `redwood_sta.c`, `redwood_apple80211.c`, `RedwoodWLAN.cpp`,
`redwood_net.c`.

---

## 2. Wi-Fi (WCN3990), priorytet

### 2.1 Łańcuch od zasilania do iOS

```
MPSS (PAS 4) ─ SMEM/SMP2P/GLINK ─ QRTR ─ usługi APPS: lokator 0x40, RMTFS 0x0e, TFTP 0x1000
   └─ root_pd ładuje wlanmdsp.mbn (TFTP) ─ wlan_pd UP ─ usługa WLFW 0x45 na QRTR      ← tu stoimy
        └─ host: ind_register → host_cap → msa_info → hyp-assign MSA → msa_ready → cap
             → BDF → CAL → FW_READY → wlan_enable(CE) → HTC/WMI → wlan0 → skan/WPA2
                  └─ en0 + Apple80211 ioctl + zdarzenia KEV → wifid → Ustawienia, DHCP (configd)
```

### 2.2 Porównanie źródeł: stałe sprzętowe

| Parametr | DT willow (downstream) | ginkgo-ML (mainline, działa) | sm6115 mainline | Wniosek dla HackiOS |
|---|---|---|---|---|
| Rejestry WCSS (`membase`) | `qcom,icnss@C800000`, 0xC800000, 8 MB | 0x0c800000, 8 MB | 0x0c800000, 8 MB | zgodne |
| Przerwania CE | SPI 0x166–0x171 | SPI 358–369 | SPI 358–369 | zgodne (12 CE) |
| SID SMMU | `iommus = <apps_smmu 0x80 0x1>` | **0x80** (0x1a0 z sm6115 daje błąd IOMMU) | 0x1a0 | **0x80**, nie kopiować z sm6115 |
| MSA | region 0x53300000, 2 MB; `qcom,wlan-msa-memory = 0x100000` | **1 MB** (2 MB: firmware pada ~50 ms po CAP) | z `memory-region` | podawać firmware **1 MB** |
| Uprawnienia MSA | icnss: HLOS → MSS_MSA + WLAN + WLAN_CE po `msa_info` | assign jak icnss; **bez `qcom,msa-fixed-perm`** (inaczej pada ~11 ms po CAL) | `qcom,msa-fixed-perm` | MP_ASSIGN 0xF/0x18/0x19 po `msa_info` |
| RMTFS | `qcom,sharedmem-uio`, 2 MB, client 1, guard; VMID HLOS+MSS_MSA | 2 MB, client 1, MSS_MSA + **NAV** | MSS_MSA + NAV | HackiOS = downstream (HLOS+MSS_MSA) |
| Zasilania | cx-mx **L8** (0,64 V), xo **L16** 1,8 V, rfa **L17** 1,304 V, ch0 **L23** 3,0–3,3 V | L8, L16, L17, L23 (ch1 = ch0) | L8, L16, L17, L23 | zgodne; włączane dopiero po pojawieniu się WLFW (icnss i ath10k) |
| SMP2P od modemu | wpis `wlan`: bit 0 force-fatal, bit 1 early-crash | — | — | przydatne do wykrywania awarii |
| Firmware | `wlanmdsp.mbn` z partycji `modem` | **telefonu** HL.3.0.2-00656, nie linux-firmware HL.2.0 | — | z partycji, jak teraz |
| BDF | — | `bdf_c3j.bin` jako `board.bin` (ginkgo = C3J) | — | willow to prawdopodobnie **C3X** → `bdf_c3x.bin` (do sprawdzenia w `/vendor/firmware_mnt/image`) |
| Ident. z QMI | — | `chip_id 0x120`, `board_id 0xff` | — | oczekiwane wartości |
| Lokator (pd-mapper) | pliki JSON pd-mappera w `/vendor` (nie zebrane) | userspace pd-mapper; w jądrze brak wpisu `qcom,sm6125` (issue #1) | `sm6115_domains` | tablica w `redwood_mss.c` = `mpss_root_pd_gps` + `mpss_wlan_pd`, **1:1 z mainline** |

### 2.3 Asercja w `wlan_pd`: co mówią źródła  ← ROZWIĄZANE 16.12

Przyczyną były zamienione elementy SMP2P (nasz 428, modemu 435), nie H1–H6. Razem z W2 (rozmowa do
`FW_READY`) opisane w `PLAN-willow-reszta.md`, pkt 7. Następny etap: W3. Reszta tego rozdziału jest historyczna.

Fakty z triangulacji:
- Android (`icnss.c`) i mainline (`ath10k qmi.c`) **niczego nie robią z WCN3990 przed pojawieniem
  się WLFW**: zasilanie (`icnss_hw_power_on`), uprawnienia MSA i całe QMI dzieją się dopiero po
  `server_arrive`. Firmware publikuje WLFW sam. Dlatego asercja 1,6 ms po UP to coś, czego
  domena potrzebuje od razu, a co nasze otoczenie robi inaczej niż Linux. Nie jest to brak
  zasilania ani MSA, co zgadza się z tym, co README już wykluczyło.
- Lokator odpowiada jak mainline dla sm6115 (`tms/servreg`, `kernel/elf_loader`, `wlan/fw`,
  `gps/gps_service`, instancja 180, `service_data` = 0). `tms/pdr_enabled` w mainline jest
  tylko w nowszych tablicach (`mpss_root_pd_gps_pdr`), nie w sm6115. Pusta odpowiedź jest więc
  poprawna, a ten trop z README słabnie.
- RMTFS w downstream willow to HLOS+MSS_MSA, czyli to samo, co robi HackiOS. NAV dodaje tylko
  mainline.
- ginkgo-ML z tym samym firmware HL.3.0.2 dostało WLFW po samym `remoteproc_mpss` + `rmtfs` +
  `tqftpserv` + `pd-mapper`. Ich awarie (~40 s bez rmtfs, ~50 ms po CAP, ~11 ms po CAL) wyglądają
  inaczej niż nasza. Nikt w znalezionych źródłach nie zgłaszał `platform_main_task:230`
  (jedyne trafienie w sieci to README tego repo).

Różnice między HackiOS a działającym Linuksem, od najbardziej podejrzanej:

| # | Różnica | Linux | HackiOS teraz | Test (jedna opcja rozruchowa, jeden start) |
|---|---|---|---|---|
| H1 | **Kanały GLINK otwierane przez modem** | `qcom_glink_rx_open()` zawsze wysyła `OPEN_ACK`, także dla kanałów bez sterownika (DS, DATA*, `glink_ssr`, `sys_mon`…) | `redwood_mss.c` l. 1472: „left unanswered”, tylko IPCRTR dostaje ACK | `OPEN_ACK` dla każdego kanału, dane z obcych kanałów logować i odrzucać; zapisać nazwy i czasy |
| H2 | **Kolejność i komplet TFTP** | `tqftpserv` działa przed startem modemu; obsługuje `/readonly/firmware/image/…`, `/readwrite/…`, opcje `blksize`, `tsize`, `rsize`, `seek`, `wsize`, `timeoutms` | ogłoszenie usług w kroku 11; log zapisuje żądania | log **każdego** żądania TFTP i odpowiedzi (błąd/plik/opcje) z czasem względem UP `wlan_pd`; szukać żądania tuż przed asercją (np. pliku, na który odpowiadamy „brak”) |
| H3 | **Usługi APPS ogłoszone od razu** | NS w jądrze po HELLO modemu wysyła `NEW_SERVER` dla wszystkich lokalnych usług | ogłoszenie w kroku 11 (po starcie) | ogłosić 0x40/0x0e/0x1000 w chwili HELLO, przed odblokowaniem modemu |
| H4 | Stan SMMU dla SID 0x80 | ath10k/icnss podpina SID 0x80 przy probe, przed startem modemu (downstream: S1 bypass) | nietknięty, po UEFI | tylko odczyt: `smmu_look()` z redwood_wifi.c dla SID 0x80 (S2CR, SMR, USFCFG) |
| H5 | NAV w RMTFS | mainline: MSS_MSA + NAV | HLOS + MSS_MSA (jak downstream) | dodać 0x2B (tani, ale mało prawdopodobny) |
| H6 | sysmon/SSCTL (QMI 0x2b, instancja 0x12) | mainline podłącza `qcom_sysmon` | brak | niski priorytet: dotyczy powiadomień SSR, nie startu PD |

Do każdego testu warto zbierać to samo: SFR (SMEM 421) w całości, bity SMP2P `wlan`
z elementu 435 i ich czas, raport PFR lokatora, listę kanałów GLINK, listę żądań TFTP i UP/DOWN
z servreg.

Ślad referencyjny (opcjonalny, decyzja użytkownika): wydanie v0.2.0 ginkgo-ML ma ten sam board-id
co willow, więc jego jądro prawdopodobnie wystartuje z RAM-u przez `fastboot boot`. Log
`dmesg` + `tqftpserv` + `pd-mapper` z prawdziwego Linuksa pokazałby dokładnie, czego modem willow
chce przy starcie `wlan_pd`. Ryzyko: ich rootfs i skrypty mogą zakładać zapis na partycjach (sprawdzić w ich dokumentacji;
nie wolno nadpisać `userdata`, gdzie jest `/var` HackiOS). Pliki jądra
i rootfs to duże binaria: pobierać tylko za zgodą.

### 2.4 Plan krok po kroku

Każdy krok za osobną opcją rozruchową, w stylu `mss_step`/`wifi_step`. Awaria modemu oznacza
restart telefonu (nie mamy SSR).

**W1. Wlan_pd bez asercji** (1–3 sesje, największa niepewność)
- Testy H1 → H2 → H3 z tabeli, każdy osobno (ginkgo-ML: „zmieniaj jedną zmienną naraz”).
- Gotowe, gdy usługa WLFW (0x45) jest na QRTR i trwa > 60 s bez asercji. `mss_ask=1` już umie
  zadać jej pytanie.

**W2. Rozmowa WLFW do FW_READY** (1–2 sesje; własny kod testowy albo od razu `qmi.c` z ath10k)

Kolejność jak `ath10k_qmi_event_server_arrive()` i `icnss_driver_event_server_arrive()`, które
są tu zgodne:
1. `IND_REGISTER` (fw_ready, msa_ready, cal/initiate_cal …).
2. Zasilania L8/L16/L17/L23 włączone tutaj (icnss robi to dopiero teraz).
3. `HOST_CAP` (HL.3.x według ginkgo-ML): `bdf_support=1`, `cal_filesys_support=1`, `cal_done=0`.
4. `MSA_INFO`: `msa_addr=0x53300000`, `size=0x100000`. Odpowiedź: lista regionów, sprawdzić
   zakresy jak ath10k.
5. ~20 ms przerwy (jak `msleep(20)` w ath10k), potem `MP_ASSIGN` każdego regionu: HLOS →
   MSS_MSA(0xF) + WLAN(0x18) + WLAN_CE(0x19), RW. Kod SCM jest w `redwood_mss.c` (RMTFS).
6. `MSA_READY`, `CAP`: oczekiwane `chip_id 0x120`, `board_id 0xff`, wersja firmware.
7. `BDF_DOWNLOAD`: BDF telefonu (26328 B, raw, w kawałkach). Dla willow prawdopodobnie
   `bdf_c3x.bin`.
8. Każdy `CAL_DOWNLOAD_IND` → **pusty** download (`total_size=0`, `end=1`), po serii `CAL_REPORT`.
   Fabryczna kalibracja jest w EFS (RMTFS). Gdy `cal_done=1`: firmware czeka w nieskończoność;
   gdy report bez odpowiedzi na download: zimna kalibracja i watchdog po ~11 ms.
9. Gotowe, gdy jest `FW_READY_IND` i przez 60 s nie ma `SFR Init: wdog`.

**W3. ath10k na LinuxKPI: `tools/mk-ath10k.sh`** (3–5 sesji)
- Ten sam Linux 7.0.14 i FreeBSD 15.1 co `mk-ath11k.sh`, z tym samym sprawdzaniem licencji
  (ath10k: ISC). Pliki: `core.c snoc.c qmi.c qmi_wlfw_v01.c ce.c htc.c htt.c htt_rx.c htt_tx.c
  txrx.c wmi.c wmi-tlv.c mac.c hw.c p2p.c`; zaślepki (`out/stubs.txt` jak teraz): `debug`,
  `thermal`, `coredump`, `leds`, `spectral`, `wow`, `bmi` (SNOC nie używa BMI).
  FreeBSD kompiluje ten rdzeń w `sys/contrib/dev/athk/ath10k` (tylko PCI), więc większość
  `#ifdef __FreeBSD__` już istnieje.
- Warstwa platformy (nowy plik obok `lx_bus.c`; sam `lx_bus.c` jest pod ath11k AHB): zasoby
  z tabeli 2.2; regulatory przez `redwood_rpm_ldo()`; `qcom_scm_assign_mem()` przez SCM
  z `redwood_mss.c`; QMI przez `redwood_qmi.c` (interfejs linuksowy, sprawdzony na ath11k);
  przerwania CE jak w redwood, wątek odpytujący co 1 ms (później GIC SPI 358–369);
  `qcom_register_ssr_notifier()` jako zaślepka; SID 0x80 w trybie bypass albo kontekst
  z mapowaniem 1:1 (`radio_space_on()` z redwood_wifi.c, `wifi_smmu=2`); bez zegarów
  (DT willow i sm6115 ich nie mają).
- Pliki firmware dla ath10k: `firmware-5.bin` (60 B, opis cech, z linux-firmware
  `ath10k/WCN3990/hw1.0`, mały plik, pobrać za zgodą), `board.bin` = BDF telefonu. Samego
  `wlanmdsp.mbn` ath10k nie ładuje: robi to modem przez TFTP.
- Własne łaty dla HL.3.x (ginkgo-ML opisuje semantykę; ich kod nie jest publiczny):
  1. `HOST_CAP` i protokół CAL (W2, pkt 3 i 8);
  2. MSA 1 MB i assign bez `msa-fixed-perm`;
  3. `WMI_INIT`: chainmask z `num_rf_chains` (u nich 0x1), nie zakodowane 0x7;
  4. `vdev_create`: `num_cfg_txrx_streams` + TLV `VDEV_TXRX_STREAMS` 2G/5G;
     `vdev_start`: pełna struktura z `preferred_tx/rx_streams`;
  5. flagi kanałów zgodne z `chan_to_phymode()` (11g bez HT/VHT); beacon/dtim domyślnie 100/1;
  6. **vdev-start STA odłożony do utworzenia peera BSS** (BSSID); nigdy peera „self” (kończy
     się asercją `wlan_vdev_free` i pętlą awarii modemu);
  7. bez `pdev_set_quiet_mode` (to samo zgłoszenie dla HL.3.2 na
     [linux-wireless](https://ratatoskr.run/linux-wireless/2026/03/15793732/t));
  8. bez `REQUEST_PEER_STATS_INFO` (3 s timeoutu); szybkość z ostatniej ramki danych.

**W4. Stacja 802.11** (1–2 sesje)
- `lx_80211.c` jest pisany pod ops mac80211, więc pasuje do ath10k. Różnica: ath11k na redwood
  używa „frame mode Ethernet”, a ath10k na WCN3990 domyślnie daje **native Wi-Fi**. Trzeba
  dopisać zamianę nagłówków 802.11 ↔ 802.3 (LLC/SNAP) w obie strony.
- Kolejność wywołań jak w mac80211: `assign_vif_chanctx` → `sta_state` (od tego zależy
  łata 6).
- WPA2: `lx_wpa.c` bez zmian. Klucze CCMP przez `set_key`, szyfruje firmware.

**W5. Interfejs `en0`** (0,5–1 sesji)
- `redwood_net.c` obsługuje dziś jeden interfejs („en0 is on %s already”), a na willow `en0`
  zajmuje USB NCM (rcon 169.254.20.20). wifid i configd traktują Wi-Fi jako `en0`. Potrzeba kilku
  interfejsów: radio na `en0`, USB na `en1` (poprawić `tools/willow.py` i rcon).

**W6. Strona iOS: z redwood bez zmian** (0,5 sesji na sprawdzenie)

Czego oczekuje `wifid` i co już jest:
- **Rejestr IOKit** (`RedwoodWLAN.cpp`):
  - `IO80211Controller` (`IOMACAddress`, `IOBuiltin`);
  - pod nim usługa klasy `IONetworkInterface` z `IO80211InterfaceRole = "Infrastructure"`,
    `IOInterfaceName`/`BSD Name = en0`, `IOInterfaceType = 6`, `IOInterfaceUnit`, `IOBuiltin`,
    `IOPrimaryInterface`;
  - bez user clienta: IO80211.framework przechodzi na ścieżkę ioctl (tak działa redwood).
- **ioctl Apple80211** (`redwood_apple80211.c`): `SIOCGA80211`/`SIOCSA80211` na gnieździe,
  `struct apple80211req` (nazwa, typ, wartość, długość, bufor). Kluczowe typy: `POWER` 19,
  `SCAN_REQ` 10 / `SCAN_RESULT` 11, `ASSOCIATE` 20 (SSID + hasło tekstem) / `ASSOCIATE_RESULT`
  21 (1 OK, 21 złe hasło, 9 timeout, 2 inne), `SSID`, `BSSID`, `STATE`, `RSSI`, `CHANNEL`,
  `CARD_CAPABILITIES`, `SUPPORTED_CHANNELS`. Układy z iOS 16.5 są już odczytane z
  IO80211.framework.
- **Zdarzenia**: KEV klasa 6, podklasa 1, kod = numer zdarzenia Apple80211 (np. 9 = koniec
  łączenia), dane zaczynają się od 16 bajtów nazwy interfejsu.
- **configd**: listuje interfejs (klasa `IONetworkInterface` z rodzicem `IO80211Controller`),
  tworzy usługę sieciową z DHCP; Ustawienia pokazują sieć jako połączoną dopiero po adresie IP.
- **Hasła**: wifid trzyma je w pęku kluczy (`wifipw_test.c`). Sieć z `fw-wifi/network` jest
  „stałym” łączeniem (`redwood_sta.c`).
- **Granica stacji** `sys/redwood_sta.h`: radio dostarcza `power/scan/heard/join/leave/state/
  channels/address`. Dla ath10k to te same funkcje co w `lx_80211.c`, nic nowego po stronie iOS.
- Przed TLS potrzebny jest poprawny czas (RTC PMIC + offset już jest).

**W7. Kryteria odbioru**: lista sieci w Ustawieniach → dołączenie WPA2 z Ustawień → DHCP →
Safari → pomiar przepustowości. Na koniec `wifi=1` „dla użytkownika”, jak w redwood.

### 2.5 Co wziąć z redwood

| Plik | Na willow |
|---|---|
| `redwood_mss.c` (SMEM, SMP2P, GLINK, QRTR, lokator, RMTFS, TFTP, servreg, SCM) | już działa; zmiany z W1; dopisać QMI WLFW (W2) |
| `redwood_qmi.c`, `sys/redwood_qmi.h`, `tools/qmi-test` | bez zmian (`qmi.c` ath10k używa tego samego interfejsu co ath11k) |
| `redwood_lx.c`, `sys/redwood_lx.h`, `wifi/lx/include`, `wifi/lx/patches` | bez zmian albo z drobnymi dodatkami nagłówków |
| `wifi/lx/src/lx_base.c` | bez zmian |
| `wifi/lx/src/lx_bus.c` | nowy odpowiednik dla SNOC (ath10k ma własny `snoc.c`, więc to cieńsza warstwa) |
| `wifi/lx/src/lx_80211.c`, `lx_wpa.c` | natywne Wi-Fi ↔ Ethernet; reszta bez zmian |
| `redwood_wifi.c` | tylko wzory: SMMU (`smmu_look`, `radio_space_on`), `wifi=1` w osobnym wątku, `fw-wifi/mac`, `fw-wifi/network`. WPSS, IPCC i AOP z WCN6750 nie mają tu zastosowania |
| `redwood_wlfw.c` | wzór „zastępstwa” WLFW na czas testów (W2), komunikaty inne (ath11k) |
| `redwood_sta.c`, `redwood_apple80211.c`, `RedwoodWLAN.cpp` | bez zmian |
| `redwood_net.c` | kilka interfejsów (W5) |

### 2.6 Szacunek i ryzyka

Razem około 7–12 sesji: W1 1–3, W2 1–2, W3 3–5, W4–W6 2–3.

Ryzyka:
1. Przyczyna asercji jest nieznana; jeśli H1–H3 nie pomogą, potrzebny ślad z Linuksa.
2. Kaprysy firmware HL.3.x: ginkgo-ML opisało ich osiem, mogą być kolejne. Każda awaria modemu
   to restart telefonu.
3. SMMU dla SID 0x80.
4. Kolizja zasilań L16/L17/L23 z BT w przyszłości.

---

## 3. Bluetooth (WCN3990)

**Sprzęt (DT willow):**
- Rdzeń BT jest w samym WCN3990. Firmware idzie po **UART**, nie przez modem, więc BT nie
  zależy od MPSS.
- UART: QUPv3_1 SE4 (globalnie SE9), `qcom,msm-geni-serial-hs` @ **0x4c90000**, funkcja `qup14`:
  GPIO10 CTS, GPIO11 RTS, GPIO12 TX, GPIO13 RX; przerwanie SPI 312, wybudzanie przez GPIO13.
- Zasilania `bt_wcn3990`: io **L9** 1,7–1,9 V, core **L17** 1,304 V, pa **L23** 3,0–3,4 V,
  xtal **L16** 1,7–1,9 V. Trzy z nich są wspólne z Wi-Fi.
- dmesg OF: `bt_power_populate_dt_pinfo: bt-reset-gpio not provided`, „clock not provided”:
  WCN3990 włącza się samymi regulatorami, bez GPIO resetu i bez zegara. Firmware w Androidzie
  wgrywa userspace (libbt-vendor) przez UART.

**Sekwencja (mainline `hci_qca.c`/`btqca.c`, zgodna z opisem w komentarzach Qualcomma):**
1. Regulatory włączone.
2. UART 2400 bd, bez kontroli przepływu: bajt **0xC0** (impuls „wyłącz”, wymusza tryb rozruchu).
3. UART 115200: bajt **0xFC** (impuls „włącz”), potem 100 ms. Zewnętrzny układ na linii TX
   dekoduje te impulsy po szybkości transmisji.
4. HCI vendor `0xFC00` [0x19]: wersja (SoC id, `rom_ver`).
5. `0xFC48` (`01 48 FC 01 <kod>`): przejście na 3,2 Mbit/s, po stronie hosta też.
6. Rampatch `crbtfw<rom_ver>.tlv` segmentami `0xFC00` [0x1E …], potem NVM `crnv<rom_ver>.bin`
   (wariant wg board id). Dla WCN3990 v2.1 to `crbtfw21.tlv` i `crnv21.bin`. Pliki są
   w `/vendor/firmware_mnt/image` albo `/vendor/firmware` telefonu (do sprawdzenia).
7. `HCI_Reset`, potem standardowe HCI.

**Po stronie jądra:** sterownik GENI UART (rejestry jak w mainline `qcom_geni_serial.c`; najpierw
odczyt `GENI_FW_REVISION_RO`, czy SE jest już w protokole UART po łańcuchu startowym) i zegar SE
dla 3,2 Mbit/s. Szacunek: 2–3 sesje do „HCI odpowiada, firmware wgrane, skan LE z jądra”.

**Strona iOS (największa niewiadoma):**
- InternalBlue wymienia iPhone'y do 8 i XR jako UART, a PCIe od Xs; iPhone X (A11) prawdopodobnie
  też ma UART, do potwierdzenia w DeviceTree. Kontroler to Broadcom, inicjalizowany przez **BlueTool** (skrypty, komendy vendor Broadcom), a bluetoothd
  mówi HCI.
- QCA nie odpowie na komendy vendor Broadcom (np. zmiana baud, zapis RAM), więc trzeba warstwy,
  która je przechwyci i odpowie, i podać bluetoothd urządzenie znakowe z H4.
- Najpierw rozpoznanie lokalne, tak jak dla wifid:
  - węzeł `bluetooth` w DeviceTree iPhone10,3 z IPSW (transport, nazwa urządzenia);
  - napisy w `BlueTool`/`bluetoothd` 16.5 (`/dev/cu.bluetooth`?);
  - log wszystkich otwarć i ioctl.
- Szacunek: od 4 do 10+ sesji, wynik niepewny.

**Ryzyko:** wspólne szyny z Wi-Fi (nie wyłączać L16/L17/L23, gdy Wi-Fi działa); impulsy
zasilania wymagają wyłączonej kontroli przepływu.

---

## 4. Podświetlenie i jasność

**Sprzęt (DT willow, dmesg OF, ginkgo-ML):**
- Sterownik LED **KTD3136/KTD3137**: dmesg „backlight ic is ktd3137”, ID w rejestrze 0x00 = 0x18.
  Siedzi na I2C **QUPv3_0 SE1 @ 0x4a84000** (GPIO4 SDA, GPIO5 SCL, `qup01`), adres **0x36**.
  Według ginkgo-ML niektóre egzemplarze mają pod tym adresem TI LM3697; rozpoznanie po
  rejestrze 0x00. Downstream zna też inne układy (w dmesg funkcja `sgm_init_registers`).
- **HWEN** = GPIO6 PMI632 (SID 2, pinctrl 0xc000).
- Panel ma `bl_ctrl_pwm`, `pwms = <PM6125 LPG kanał 0>`, max 0xfff: downstream steruje jasnością
  **PWM z PM6125** (SID 1, LPG @ **0xb300**, 1 kanał), a KTD ma `0x06 = 0x1b` (PWM włączony).
  Kanały LPG w PMI632 @0xb300 (`lpg@1..3`) to dioda powiadomień, nie podświetlenie.

**Rejestry KTD3136** (ginkgo-ML `ktd3136.c`):

| Rej. | Znaczenie |
|---|---|
| 0x00 | ID (0x18) |
| 0x02 | tryb: 0xC9 włączony (ILED_FS 20,2 mA), 0x98 wyłączony (wartość downstream) |
| 0x03 | sterowanie: bit 1 = skala liniowa |
| 0x04 / 0x05 | jasność 11-bit: najpierw LSB (bity 2:0), zapis MSB (bity 10:3) zatrzaskuje wartość |
| 0x06 | PWM: bit 7 odwrócony (0 = PWM włączony); 0x9B = PWM wyłączony, 0x1B = downstream |

ginkgo-ML wyłącza PWM i steruje samym I2C, bo bez PWM z LPG prąd LED był zerowy.

**Rejestry LPG** (typowy układ Qualcomm LPG, do potwierdzenia odczytem): +0x41 rozmiar/zegar,
+0x42 preskaler, +0x43 typ, +0x44/0x45 wartość PWM, +0x46 włączenie, +0x47 synchronizacja.

**Plan:**
1. Tylko odczyt: rejestry KTD przez I2C (jak w redwood: piny przejmowane na czas transakcji,
   bit-bang) i rejestry LPG PM6125 przez SPMI. Pytanie: czy UEFI zostawiło PWM?
2. Jeśli PWM działa: jasność = wartość PWM w LPG (tylko SPMI, wzór dostępu i blokady
   `redwood_spmi_lock()` z `redwood_torch.c`). Jeśli nie: ścieżka I2C jak w ginkgo-ML.
3. iOS: ustalić, jak CoreBrightness (backboardd) ustawia jasność. Logować wszystkie
   `setProperties`/external methods w `MiniIOMobileFramebuffer.cpp` podczas ruchu suwaka (ta
   sama metoda, która znalazła żądania wifid), potem mapować na poziom 0–2047. Do tego
   wygaszanie przy blokadzie (tryb 0x98).

Szacunek 1–2 sesje, ryzyko małe.

---

## 5. Wibracja

**Sprzęt:** silnik ERM zasilany z **LDO wibratora PMI632**: SID 3, peryferal @ **0x5700**,
`qcom,qpnp-vibrator-ldo`, 3,0 V, `qcom,disable-overdrive`. dmesg OF: „Vibrator LDO successfully
registered: uV = 3000000”.

**Rejestry**, w których downstream i mainline się zgadzają:

| Adres | Znaczenie |
|---|---|
| 0x5708 | STATUS1, bit 7 = VREG_READY (czekać po włączeniu) |
| 0x5740 | VSET_LB = mV & 0xFF |
| 0x5741 | VSET_UB = mV >> 8 (3000 mV = 0x0BB8 → 0xB8, 0x0B) |
| 0x5746 | EN_CTL, bit 7 = włącz |

Zakres 1504–3544 mV, krok 8 mV. Downstream: minimum 50 ms gry. Uwaga: mainline
`pm8xxx-vibrator.c` (`qcom,pmi632-vib`) dla drugiego bajtu robi przesunięcie `<< 8` z maską
0xF, co wygląda na błąd; trzymać się downstream (`>> 8`).

**iOS:** ścieżka z redwood jest gotowa: urządzenie „Actuator” wtyczki HAL (gałąź `userland`)
pisze do `/dev/redwood-haptic` (`redwood_haptic.c`). Na willow zamiast
przebiegów AW86927 wystarczy włącz/wyłącz: krótki impuls (30–50 ms) na „tap”, ciągłe dla
dłuższych, z limitem czasu jak `HAPTIC_MAX_MS`.

Szacunek 1 sesja, ryzyko małe (jeden peryferal PMIC, zapis z odczytem kontrolnym i biała lista).

---

## 6. Kamera

**Sprzęt (DT willow):** stos **msm camera v2** (nie Spectra/CAMX jak w redwood):

| Blok | Adres | Uwagi |
|---|---|---|
| `msm-cam` | 0x5c00000 | |
| CSIPHY v3.5 ×3 | 0x1628000 / 0x1629000 / 0x162a000 | mux zegara 0x5c00120 / 124 / 128; SPI 72–74 |
| CSID v5.0 ×4 | 0x5c30000 + n·0x400 | SPI 208–211; `vdd_sec` 1,2 V |
| ISPIF v3.0 | 0x5c31000 | mux 0x5c00020 |
| VFE48 ×2 | 0x5c10000 / 0x5c14000 | VBIF 0x5c40000 |
| CPP | 0x5c04000 | dmesg: HW 0x60010004 |
| CCI | 0x5c0c000 | SPI 207; master 0: GPIO37/38, master 1: GPIO39/40 |
| `cam_smmu` | SID 0x420/0x421 (VFE) | |

MCLK to 24 MHz (`0x16e3600`). Kamery w DT:

| Węzeł | CSIPHY | MCLK GPIO | reset GPIO | CCI master |
|---|---|---|---|---|
| `camera@0` | 0 | 34 | 48 | 0 |
| `camera@1` | 1 | 36 | 46 | 0 |
| `camera@2` | 2 | 36 | 42 | 1 |
| `camera@3` | 2 | 35 | 45 | 1 |
| `camera@4` | 1 | 44 | 47 | 1 |

Zasilania i GPIO sekwencji są w węzłach `cam_v*`.

**Triangulacja:** mainline `camss` dla **SDM660** ma ten sam układ przesunięć od bazy (CSID
+0x30000 co 0x400, ISPIF +0x31000, VFE +0x10000/+0x14000, CCI +0xc000, mux CSIPHY
+0x120/124/128; sprawdzone w `sdm630.dtsi`). Bloki: CSIPHY 3ph 1.0, CSID 4.7 (w downstream
nazywany v5.0), VFE 4.8. To najlepsze źródło rejestrów dla trinket.

**Sensory** (lista blobów ginkgo; willow to ta sama rodzina, egzemplarz trzeba rozpoznać po
chip ID; role przypisane po rozdzielczości, do potwierdzenia):

| Kamera | Warianty |
|---|---|
| główna 48 MP | **S5KGM1** (sunny/ofilm) albo IMX582 (qtech) |
| szeroka | OV8856 albo S5K4H7 |
| makro | OV02A10, GC2375H albo HI259 |
| głębia | GC02M1 |
| przednia | OV13855 albo OV13B10 |

Mainline ma sterowniki z tablicami rejestrów dla **OV8856, OV02A10, OV13B10**. Resztę trzeba
wyczytać z `libmmcamera_ginkgo_<sensor>.so` telefonu.

**Korekta planu:** `PLAN-gold-gpu-aparat.md` wymienia `com.qti.sensormodule.*.bin` (CamX). Na
trinket userspace to mm-camera: `libmmcamera2_sensor_modules.so`, `libmmcamera_ginkgo_*.so`,
chromatix. Tego trzeba szukać w sekcji 0 planu.

**Plan:**
1. Chip ID przez CCI dla każdej kamery: zasilanie z węzła, MCLK, reset.
2. Surowa klatka ścieżką RDI: CSIPHY → CSID → ISPIF → zapis RDI w VFE, bez potoku pikseli.
3. Debayer w istniejącym `camera_isp.c`.
4. Podgląd w Aparacie przez userland z redwood.

Szacunek 6–12 sesji. Ryzyko średnie i wysokie: zegary GCC `camss_*`, GDSC, SMMU dla VFE.
Przy okazji można zrobić latarkę: flash LED PMI632 @0xd300 (inny blok niż PM8350C
w `redwood_torch.c`).

---

## 7. Czujniki

**Sprzęt:** w DT willow nie ma węzłów czujników na I2C APPS. `qcom,msm-ssc-sensors` oznacza, że
akcelerometr, czujnik zbliżeniowy, czujnik światła i kompas są podłączone do **ADSP** (domena
`msm/adsp/sensor_pd`, instancja 74). Bloby Androida: `libssc.so`, `sensors.ssc.so`,
`/vendor/etc/sensors/config/*.json`, `sns_reg_config`. Konkretne części willow są w tej
konfiguracji (kandydaci z listy: ICM4x6xx, LSM6DSO, BMI160, AK991x, STK3x3x, TMD2725).

**Łańcuch:**
1. ADSP przez PAS (id 1, `pil_adsp_region` 0x55300000, 34 MB), wzór `redwood_adsp.c`.
2. SMP2P, GLINK, QRTR.
3. Lokator dla domen ADSP (`audio_pd`, `root_pd`, `sensor_pd`).
4. **FastRPC**: sensor_pd czyta swój rejestr i pliki JSON z systemu plików APPS (rola
   `hexagonrpcd`).
5. Klient QMI usługi SNS z protobuf w środku (libssc, iio-sensor-proxy MR 381).
6. W iOS: wirtualne usługi HID w backboardd (akcelerometr, zbliżeniowy, ALS), ta sama technika,
   którą `inject.c` już stosuje dla dotyku. CoreBrightness czeka na ALS (`waitForALSArrival`
   jest już przechwycone).

Szacunek 8–15 sesji, ryzyko wysokie (FastRPC + rejestr + protobuf).

---

## 8. Rekomendowana kolejność

1. **Wibracja** (1 sesja) i **jasność** (1–2 sesje): szybki efekt, małe ryzyko; jasność jest też
   potrzebna do wygaszania przy blokadzie.
2. **Internet po USB** (z sekcji 6 planu: nadawanie CDC-NCM + ICS w Windows). Daje sieć
   i Safari, zanim ruszy Wi-Fi, i szybszą pętlę testów.
3. **Wi-Fi W1** (tanie eksperymenty H1–H3, każdy jednym startem), potem W2 → W3 → W4 → W5 → W6.
   Jeśli W1 utknie: ślad referencyjny z ginkgo-ML (za zgodą użytkownika).
4. **Bluetooth, część jądra**, dopiero gdy Wi-Fi działa stabilnie (wspólne zasilania, jedna
   zmienna naraz). Integracja z iOS opcjonalna, po rozpoznaniu BlueTool i bluetoothd.
5. **Kamera** (po GPU i Gold, jak w planie).
6. **Czujniki** na końcu.

App Store wymaga osobnego tematu (SEP/FairPlay/Apple ID); Wi-Fi go nie rozwiąże.

---

## Dodatek: stałe Wi-Fi i BT w jednym miejscu

| Co | Wartość |
|---|---|
| WCSS `membase` | 0x0C800000, 8 MB |
| CE IRQ | GIC SPI 358–369 |
| SID SMMU (apps_smmu @0xc600000) | 0x80, maska 0x1 |
| MSA | 0x53300000; firmware dostaje 1 MB; region 2 MB (drugi MB to zapas) |
| VMID | HLOS 0x3, MSS_MSA 0xF, WLAN 0x18, WLAN_CE 0x19, NAV 0x2B |
| Usługi QRTR | WLFW 0x45 (v1, inst. 0), lokator 0x40, RMTFS 0x0E, TFTP 0x1000, servreg notifier 0x42 (inst. 180) |
| Domeny | `msm/modem/root_pd` (tms/servreg, gps/gps_service), `msm/modem/wlan_pd` (tms/servreg, kernel/elf_loader, wlan/fw), inst. 180 |
| SMP2P modem → APPS | element 435 (nasz do modemu: 428 = 427 + numer procesora; w `qcom,smem` pierwszy jest PRZYCHODZĄCY); wpis `wlan`: bit 0 force-fatal, bit 1 early-crash |
| Zasilania Wi-Fi | L8 0,64 V, L16 1,8 V, L17 1,304 V, L23 3,0–3,3 V |
| Zasilania BT | L9 1,7–1,9 V, L17, L23 3,0–3,4 V, L16 |
| UART BT | 0x4C90000 (QUPv3_1 SE4), GPIO10–13, SPI 312 |
