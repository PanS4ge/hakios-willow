# WillowCam: aparat na willow

## Stan (16.12): systemowy Aparat pokazuje prawdziwy obraz

OV8856 (8 Mpix, gniazdo 3) daje 30 klatek/s, 1632x1224, RAW10. Sterownik `xnu/files/bsd/dev/willow_camstream.h` robi z tego
`/dev/redwood-camera` (umowa: `xnu/files/bsd/sys/redwood_camera.h`), a gotowa `libredwood-media.dylib` w mediaserverd
zamienia to na tylną kamerę iOS. Osobna aplikacja ani `willowcamd` nie są potrzebne.

| gniazdo | co odpowiada | stan |
|---|---|---|
| 0 | Samsung S5KGM1, 48 MP, adres 0x2d (silnik ostrości 0x0c, pamięć 0x52) | rozpoznany, bez sterownika |
| 1 | tylko pamięć 0x52 | sensor nieznany |
| 2 | OV13855, 13 MP, 0x36 | rozpoznany, bez sterownika |
| 3 | OV8856, 8 MP, 0x10 | **działa** |
| 4 | silnik ostrości 0x0c, pamięci 0x50/51/54 | sensor nieznany |

Droga klatki: sensor → CSIPHY2 (4 linie po 720 Mbit/s) → CSID0 → ISPIF → VFE0 RDI0 → SMMU → 4 bufory. Bez przerwań: stan VFE
co 2 ms. Włącza się przy pierwszym odczycie urządzenia, gaśnie po zamknięciu albo 3 s bez odczytu.

Próby bez wgrywania jądra (`sysctl`): `willow_cam_source` 0 sensor, 1 generator w CSID (wszystko oprócz sensora), 2 sztuczne
pasy (sam iOS); `willow_cam_mode` 1 = 3264x2448 (**nie sprawdzone**); `willow_cam_tweak="adres=wartość …"`; `willow_cam_select`
= GPIO 123. Jedna klatka na komputer: `out/grab.sh` (dd z urządzenia), potem RAW10 → PNG.

Rejestry sensora: `python -I tools/willow-camtable.py ov8856.c camera-ov8856.tab` z pliku Linuksa (GPL, **nie trafia do repo**),
wynik do `willow-hackios-userland/fw-camera/`. Plik w `/private/var/mobile/Library/Willow/` ma pierwszeństwo: tylko do prób.

Zapis zdjęcia (16.12: działa, JPEG 4032x3024 powiększony z klatki 1632x1224):
- mediaserverd padał na pierwszym zdjęciu: `MiniIOSurface: cannot map surface … into the client`. Zabrakło mu **adresów**, nie
  pamięci: XNU daje programom mniejszą przestrzeń, gdy RAM <= 3 GB, a tu jest 3040 MB. Próg w `pmap_max_64bit_offset` to teraz 2 GB;
- HEIC koduje procesor, ok. 6,5 s: kto zamknie Aparat wcześniej, traci zdjęcie. `willow_scale` ustawia raz (znacznik
  `WillowPhotoDefaults`) JPEG (`CAMUserPreferenceCaptureEncodingBehavior` = 1) i Live Photo wyłączone (`…DesiredIrisMode` = 0);
- Live Photo nie działa: film kończy się błędem AVFoundation -11800;
- ikona na ekranie początkowym: SpringBoard pyta MobileGestalt o `still-camera`, a ten odpowiada z pamięci podręcznej w /var.
  `willow_scale` wpisuje tam 1 (CacheData, bajt 496; `rear-facing-camera` 3616). Miejsce dowolnego klucza: wpis w tablicy
  libMobileGestalt, 16 bitów pod 0x9a, razy 8. Loader dodaje też `/arm-io/isp` z `camera-rear`.

Pułapki:
- wywracanie telefonu przy sondzie = pełna pula `ml_io_map` (8 MB): `kmem_alloc(io_submap, 393216) failed with 3`.
  `IO_MAP_SIZE` 32 MB (`xnu/willow-local.patch`). To nie był TrustZone ani modem;
- blok kamer nie odpowiadał bez `gcc_camera_ahb_clk` (GCC + 0x17008);
- SMMU: jeden wpis 0x420/maska 3 jest odrzucany (odczyt 0); trzeba dwóch z drzewa urządzeń: 0x420/0 i 0x421/2;
- tryby 3264x2448 i 1632x1224 w ov8856.c mają własny reset i PLL pod inny kwarc: przy 19,2 MHz trzeba je pominąć.

Czego brakuje: Live Photo; filmy nie sprawdzone; przednia kamera (OV13855?) czarna; główna 48 MP; strojenie kolorów
(`/redwood/fw/camera-<nazwa>.isp`); przy ruchu widać czasem poziome rozcięcie obrazu (linia w poprzek linii sensora, więc raczej
rysowanie na ekran niż VFE).

---

Dalej: wcześniejsze kroki i fakty sprzętowe (historia).

Cel i kolejność kroków: `PLAN-willow-reszta.md`, punkt 8, akapit „Kamera – projekt”. W skrócie:
jądro → surowe klatki → `willowcamd` → aplikacja WillowCam (TrollStore) → przekierowanie
AVFoundation w aplikacjach („tu nie przejdziesz, idź do naszego”).

Ten plik zbiera fakty sprzętowe do **kroku 1: „sensor odpowiada”**, czyli zasilić sensor, podać
mu zegar i odczytać jego ID po magistrali CCI. Źródła: dt telefonu (`out/collect/willow-dt.txt`,
linie ~7110–7820) oraz mainline Linux (`gcc-sm6125.c`, `pinctrl-sm6125.c`) jako opis rejestrów.
Kod Linuksa jest na GPL, więc piszemy własny kod według opisu rejestrów, bez kopiowania.

## Magistrala CCI (I2C kamer)

| | |
|---|---|
| Kontroler | `qcom,cci@5c0c000`, 16 KB, przerwanie SPI 0xcf (207) |
| Zasilanie | GDSC `camss_top` (GCC + 0x5607c) |
| Zegary | camss_ahb, camss_top_ahb (GCC 0x560a0), cci_ahb (0x52020), camss_cci (0x5201c), cci_src = RCG 0x52004, 19,2 MHz (dt `qcom,clock-rates`) |
| Piny | master 0: GPIO 37 SDA, 38 SCL; master 1: GPIO 39 SDA, 40 SCL; funkcja 1 (`cci_i2c`) |
| Rodzaj | camera v2, CCI jak w SDM660 (mainline: `qcom,msm8996-cci`, `i2c-qcom-cci.c`); prędkości w dt: `qcom,i2c_standard_mode` i inne (podnody CCI, linie ~7402–7457) |

## Gniazda kamer (dt `qcom,camera@N` pod CCI)

| gniazdo | CSIPHY | CCI | MCLK (GPIO, zegar) | reset | zasilanie (dt) |
|---|---|---|---|---|---|
| 0 | 0 | M0 | GPIO 34, MCLK0 | GPIO 48 | VIO = PM6125 L12 1,8 V; VANA 2,8 V przez GPIO 41; VDIG 1,104 V przez GPIO 119; VAF 2,8 V przez GPIO 86 |
| 1 | 1 | M0 | GPIO 36, MCLK2 (zegary 0x50/0x51 w dt; pin wspólny z gniazdem 2) | GPIO 46 | VIO L12; VANA = `cam_avdd_fixed_regulator` (GPIO 131); custom GPIO 100, 101 |
| 2 | 2 | M1 | GPIO 36, MCLK2 | GPIO 42 | VIO L12; VANA GPIO 131; VDIG przez GPIO 49; custom 100, 101 |
| 3 | 2 | M1 | GPIO 35, MCLK1 | GPIO 45 | VIO L12; VANA GPIO 131; VDIG przez GPIO 49; custom 123 |
| 4 | 1 | M1 | GPIO 44, MCLK3 (etykieta w dt: MCLK4) | GPIO 47 | VIO L12; VANA GPIO 131; VDIG PM8008 L1; VAF przez GPIO 86 |

- Wszystkie gniazda mają w dt mount-angle 90 i pozycję 0. Która kamera jest przednia, ustala
  userspace Xiaomi (`libmmcamera_*`), więc trzeba to sprawdzić odczytem ID.
- W dt są też odwołania do PM8008 (PMIC kamer, I2C GENI `i2c@4a84000`, adres 0x9: L1 1,2 V,
  L2 1,104 V, L3 2,8 V, L5 2,8 V), ale węzeł `qcom,pm8008@9` ma status `disabled`. Gniazda 0–3 da
  się więc zasilić samymi GPIO, L12 i stałym regulatorem. **Gniazdo 3 jest najprostsze na start:**
  L12 + GPIO 131 + GPIO 49, MCLK GPIO 35, reset GPIO 45, CCI M1.
- Na tej samej szynie GENI jest `fsa4480@43` (przełącznik audio USB-C).

## Zegary GCC (baza 0x1400000; offsety z gcc-sm6125.c)

| zegar | rejestr |
|---|---|
| MCLK0..3 RCG (cmd_rcgr) | 0x51000, 0x5101c, 0x51038, 0x51054 (mnd 8 bit, hid 5 bit) |
| MCLK0..3 gałąź (enable bit 0) | 0x51018, 0x51034, 0x51050, 0x5106c |
| MCLK: częstotliwości | 19,2 MHz = TCXO /1 (bez PLL, na start wystarczy); 24 MHz = GPLL9 M/N 1/24 |
| CCI src RCG | 0x52004 (37,5/50/100 MHz z GPLL0 albo TCXO) |
| CSIPHY0 / CSID0 / timer (na krok 2) | 0x55018 / 0x5504c / 0x5301c |

## Piny (TLMM, funkcje z pinctrl-sm6125.c)

- `cam_mclk`: GPIO 34, 35, 36 funkcja 1; GPIO 44 funkcja 7;
- `cci_i2c`: GPIO 37–40 funkcja 1;
- reset, VANA, VDIG, VAF i custom to zwykłe wyjścia GPIO (funkcja 0).

## Krok 0: pierwszy odczyt (11.12)  ← ZROBIONE

`sysctl -w kern.redwood.willow_cam_look=1` (jądro, `redwood_battery.c`): tylko odczyt rejestrów GCC,
bez dotykania samego bloku kamer (przy wyłączonych zegarach jego odczyt mógłby zawiesić magistralę).
Wynik: GDSC camss_top = 0x00222001 (SW_COLLAPSE, wyłączony), wszystkie gałęzie (camss_top_ahb,
cci_ahb, camss_cci, mclk0–3, csiphy0, csid0) = 0x80000000 (CLK_OFF), RCG CCI i MCLK0/1 wyłączone
(ROOT_OFF), konfiguracje 0x00100000. Czyli: offsety z gcc-sm6125.c pasują (wartości są typowe dla
resetu, nie 0 i nie śmieci), a UEFI niczego w kamerach nie włączył. Krok 1 zaczyna od zera.

## Krok 1: skan gniazd  ← ZROBIONE (16.12; przyczyna wywracania: pula map, patrz „Stan”)

`xnu/files/bsd/dev/willow_camera.c`, `sysctl -w kern.redwood.willow_cam_probe=N` (1 wszystkie gniazda,
10–14 jedno, 2 sam odczyt). Dwie próby, obie przy działającym modemie (`mss_step`), obie skończyły się
paniką od razu po poleceniu: run 1025 (stary tryb 2: piny czytane we wszystkich trzech kaflach) i run 1026
(nowy tryb 2: tylko odczyt, każdy pin we własnym kaflu). Samo czytanie wystarcza, więc to nie zasilanie
ani zegary. Treść paniki przepadła: loader przewijał cały log na ekranie, zanim go zapisał (poprawione,
teraz najpierw zapis). **Przyczyna nieznana**; nie wiadomo nawet, czy to była panika jądra, czy reset z TrustZone.

Od 16.12 (zbudowane, **nie sprawdzone na telefonie**): każdy rejestr jest najpierw czytany przez
`willow_try_read32()` (`willow_wlan.c`, zaczep w `osfmk/arm64/sleh.c`). Błąd magistrali nie kończy wtedy jądra,
tylko daje w logu „GPIO N DOES NOT ANSWER”; gniazdo, w którym coś nie odpowiada, zostaje nietknięte. Przed resetem
z TrustZone to nie chroni. Nowe tryby: `100+pin` czyta jeden pin, `300`–`303` jeden MCLK, `20`–`24` to gniazdo
z pinami „custom” (100/101 albo 123) w stanie wysokim.

Próba: obraz bez `mss_step`, potem

    bash tools/willow-cam-test.sh          # sam odczyt, po jednym rejestrze
    bash tools/willow-cam-test.sh 3        # gniazdo 3: jaki to sensor
    bash tools/willow-cam-test.sh block    # blok kamer w SoC (krok 2a)

Skrypt zapisuje każdy krok na komputerze (`out/cam-test.txt`), zanim o niego poprosi, więc ostatnia linia mówi,
co wywróciło telefon, nawet gdy log przepadnie.

Kafle wszystkich 133 pinów (tabela wyjęta z jądra Linuksa w OrangeFox; nasza się zgadzała):
west 0–9, 14–17, 22–33, 87–93; south 34–37, 44–86, 94–103, 117–120, 129–132; east 10–13, 18–21, 38–43,
104–116, 121–128.

## Krok 2a: sam blok kamer w SoC  ← ZROBIONE (16.12, odpowiada 8 z 8 części)

`willow_cam_probe=3`, czyli `bash tools/willow-cam-test.sh block`: włącza domeny camss_top i camss_vfe0, zegary z
kwarcu (19,2 MHz, bez PLL i bez zmian napięć), czyta rejestr wersji CCI, CSIPHY0–2, CSID0, ISPIF i VFE0, potem
wszystko wyłącza w odwrotnej kolejności. Nie rusza żadnego pinu ani sensora. Adresy bloków są z drzewa urządzeń
telefonu, zegary z gcc-sm6125.c. Bez tego, co ten krok powie, nie ma co pisać toru obrazu (CSIPHY → CSID → ISPIF → VFE
→ pamięć).

Co znalazły próby w tym przebiegu, razem z nazwą sensora rozpoznaną po ID, jest w `kern.redwood.willow_cam_found` i w
Ustawienia → Willow → Kamery. Samej próby nie da się stamtąd uruchomić, bo odczyty wywracały telefon.

## Krok 1: przepis

1. L12 na 1,8 V przez RPM (`redwood_rpm_ldo("camera VIO", 12, 1800000)`), potem GPIO 131 = 1
   (AVDD 2,8 V; dt: ramp 100 µs) i GPIO VDIG gniazda = 1.
2. GDSC camss_top on, zegary CCI on, CCI src 19,2 MHz.
3. MCLK gniazda: RCG z TCXO /1 → 19,2 MHz, gałąź on, pin w funkcji `cam_mclk`.
4. Reset: 0, ~1 ms, potem 1, odczekać ~10 ms (sensory chcą kilka tysięcy cykli MCLK).
5. CCI: reset kontrolera, konfiguracja mastera (standard 100 kHz, czasy z dt), potem
   **skan adresów**: dla każdego adresu 7-bitowego zapis 2 bajtów numeru rejestru i odczyt 2–3
   bajtów. ACK oznacza, że coś tam jest.
6. Typowe ID (**do sprawdzenia w datasheetach/bibliotekach**, adresy 8-bitowe):

| sensor | adres | rejestr ID | wartość |
|---|---|---|---|
| S5KGM1 (48 MP) | 0x20 / 0x5a | 0x0000 | 0x08d1 |
| IMX582 (48 MP) | 0x34 | 0x0016 | 0x0582 |
| OV8856 (szeroki) | 0x6c / 0x20 | 0x300a | 0x00885a |
| S5K4H7 (szeroki) | 0x5a / 0x20 | 0x0000 | 0x487b |
| OV13B10 / OV13855 (przód) | 0x6c / 0x20 | 0x300a | 0x560d42 / 0xd855 |
| GC02M1 (głębia) | 0x6e | 0xf0 (8-bit) | 0x02e0 |
| OV02A10 (makro) | 0x78 | 0x02 (strona 0) | 0x2509 |

Wynik: lista „gniazdo → adres → ID” w logu jądra (boot-arg np. `cam_probe=1`), czyli który
wariant sensorów ma ten egzemplarz. To decyduje o kroku 2.
