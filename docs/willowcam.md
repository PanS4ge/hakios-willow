# WillowCam: aparat na willow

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

## Krok 1: skan gniazd  ← WYWRACA TELEFON (16.12), odłożony

`xnu/files/bsd/dev/willow_camera.c`, `sysctl -w kern.redwood.willow_cam_probe=N` (1 wszystkie gniazda,
10–14 jedno, 2 sam odczyt). Dwie próby, obie przy działającym modemie (`mss_step`), obie skończyły się
paniką od razu po poleceniu: run 1025 (stary tryb 2: piny czytane we wszystkich trzech kaflach) i run 1026
(nowy tryb 2: tylko odczyt, każdy pin we własnym kaflu). Samo czytanie wystarcza, więc to nie zasilanie
ani zegary. Treść paniki przepadła: loader przewijał cały log na ekranie, zanim go zapisał (poprawione,
teraz najpierw zapis). **Przyczyna nieznana.** Następna próba: bez `mss_step`, z nowym loaderem, po jednym pinie.

Kafle wszystkich 133 pinów (tabela wyjęta z jądra Linuksa w OrangeFox; nasza się zgadzała):
west 0–9, 14–17, 22–33, 87–93; south 34–37, 44–86, 94–103, 117–120, 129–132; east 10–13, 18–21, 38–43,
104–116, 121–128.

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
