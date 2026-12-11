# Plan: rdzenie Gold, akceleracja GPU, aparat (willow, 2026-12-09)

To nie ma być telefon do codziennego używania (nie „main”). Celem jest porządny pokaz iOS na
willow, bez szlifowania każdego detalu.

Kolejność:
1. **USB** (sekcja 6): sieć i konsola po kablu, czyli szybka pętla testowa bez wchodzenia za każdym
   razem do OrangeFoxa.
2. **Gold → GPU → aparat**. Szybszy CPU pomaga wszystkiemu (także kompilacji shaderów Mesy),
   a podgląd aparatu potrzebuje działającego GPU.
3. Wi-Fi, bateria.
4. Reszta z sekcji 7.

Wszystkie trzy etapy potrzebują plików z telefonu. Najlepiej zebrać je za jednym razem, w jednej
sesji OrangeFoxa (sekcja 0).

---

## 0. Jedna sesja w OrangeFoxie: zebranie wszystkiego

- **GPU:** z `/vendor/firmware` skopiować `a610_zap.mdt`, `a610_zap.b0*` i `a630_sqe.fw`
  do `willow-hackios-userland/fw-a610/`.
- **Aparat:**
  - pliki modułów sensorów z `/vendor/lib64/camera/com.qti.sensormodule.*.bin` (i ewentualnie
    `com.qti.tuned.*`) do `fw-camera/`;
  - drzewo urządzeń z `/sys/firmware/fdt` (cam-sensor*, cci, csiphy, camcc).
- **Gold** (diagnostyka pod linuksowym kernelem OrangeFoxa, który startuje tym samym łańcuchem):
  - `cat /sys/devices/system/cpu/cpu4/cpufreq/cpuinfo_cur_freq` oraz `scaling_available_frequencies`;
  - odczyt rejestrów OSM Gold (`0x0f523000`: słowo 0, 0x1c–0xb8, 0x700–0x840) przez `devmem`,
    jeśli busybox go ma. Pytanie, na które to odpowiada: czy pod Linuksem OSM Gold jest już
    zaprogramowany (enable 3)? Jeśli tak, robi to kernel Androida (clk-cpu-osm) i trzeba skopiować
    jego sekwencję. Jeśli nie, robi to firmware tylko przy ścieżce Androida.

## 1. Rdzenie Gold (największy zysk, około 6× na 4 rdzeniach)

**Stan (run 47):**
- Silver: zmierzone 1800 MHz, działa.
- Gold: 298 MHz.
- OSM Gold (`0xf523000`): enable 2; sekwencer, PLL i sterowanie napięciem (0x1c–0xb8, 0x7xx,
  0x8xx) to same zera. Tabela LUT jest wypełniona. Wpis „row 6” nic nie daje.
- **Nie używać `osm_dump=1` w kernelu**: zawiesza system po około 84 s. Opcja `osmdump=1`
  w loaderze jest bezpieczna.

**Stan (run 49–50, nowsze; zastępuje część powyższego):**
- Zera w OSM Gold to stan *przed* startem rdzeni. Po PSCI CPU_ON TrustZone programuje OSM Gold
  prawie tak samo jak Silver: zrzut loadera w 60. s (`osmdump=2`) ma tylko 22 słowa różnicy.
  OSM mówi „wiersz 6 = 1804 MHz”, a licznik cykli Gold pokazuje 1804M/s.
- Mimo to rdzenie Gold **naprawdę** liczą z prędkością ~296 MHz. Test bez skoków (64 zależne
  dodawania, `osm_dump=1`) dał 296–299 MHz, pamięć podręczna jest włączona (SCTLR C/I = 1),
  MIDR 0x51af8002 (Kryo 260 Gold). Silver: 1803 MHz.
- Pod Linuksem OrangeFoxa ta sama pętla powłoki (taskset) na cpu4 trwa 3,35 s, na cpu0 7,1 s,
  więc Gold jest tam ~2,1× szybszy od Silver, czyli naprawdę ~2 GHz. Sprzęt i firmware są
  w porządku; Linux robi coś, czego my nie robimy.
- Węzeł `qcom,clk-cpu-osm-trinket` w DT **nie ma regulatorów** (żadnego CPR4/vdd_perfcl), więc
  napięcie nie jest sprawą sterownika. Kandydaci:
  a) **LMh DCVSh** (`qcom,msm-hw-limits` @ 0xf550800 dla klastra 1, `qcom,plat-mitigation-disable`):
     `msm_lmh_dcvs.c` przy starcie woła SCM (LIMITS_DCVSH: thermal/crnt/rel/bcl ENABLE, profil).
     Bez tego LMh może trzymać Gold na najniższym zegarze, niezależnie od wiersza OSM.
  b) przełącznik źródła zegara klastra (bezpieczne GPLL0 ~300 MHz zamiast PLL z OSM);
     do sprawdzenia przez debugcc (`syscon@f11101c`, mux pomiarowy CPU) z loadera.
- `osm_dump=1` w kernelu jest już bezpieczny: pętla kończy się na `real_ncpus` (7). Wcześniejsze
  zawieszenie to było przypięcie do nieistniejącego 8. rdzenia.

**Kroki:**
0. (nowe) Najpierw a): w kernelu, za opcją `lmh=1`, te same wywołania SCM co `msm_lmh_dcvs.c`
   (z ginkgo-q-oss), potem test `osm_dump=1`. Jeśli Gold nie przyspieszy: b) pomiar zegara
   przez debugcc.
1. Źródło prawdy: `drivers/clk/qcom/clk-cpu-osm.c` i `trinket.dtsi` z kernela Xiaomi ginkgo
   (willow = ginkgo, SM6125), plus wynik sekcji 0. Celem jest dokładna lista zapisów dla perfcl:
   PLL, sekwencer, CPR/napięcie, enable.
2. Loader: nowa opcja `osm_gold=1`, która przed startem kernela programuje OSM Gold tą
   sekwencją, ustawia enable=3 i wiersz 6 (1804 MHz). Weryfikacja na dwa sposoby: licznik cykli
   OSM (0x9c0) oraz pętla pomiarowa (`cpuprobe=1`). Jeśli się nie zgadza, wraca do stanu firmware.
3. Najpierw jeden wiersz niżej (np. 1.4 GHz), potem 1804, na końcu 2016 MHz (`osm=2`). Sprzętowy
   LMh nadal pilnuje temperatury (limit 0x704 odczytany jako 2995 MHz).
4. Po sukcesie: `small_cores` w loaderze z `0xf0` na `0x0f`, żeby planista XNU wysyłał UI
   (SpringBoard, backboardd) na Gold.

**Ryzyko:** złe napięcie lub PLL kończy się zawieszeniem przy starcie i resetem. Telefonu to nie
uszkodzi, napięcia pochodzą z tabeli firmware'u. Każdy krok jest za osobną opcją rozruchową.

## 2. Akceleracja GPU (Adreno 610)

**Stan (run 46):**
- Log: `no fw/a610_zap.mdt`, a potem `the system draws in software`.
- Kernel wyłącza GPU, a CoreAnimation rysuje programowo na CPU.
- Sterownik (`redwood_a610.c`) z `a610_zap=1` już raz rysował na panelu (2026-10-25).

**Kroki:**
1. Firmware z sekcji 0 do `fw-a610/`. Dopisać do `build_root_apfs.py` instalację do `root/fw/`,
   tak jak `build.sh` (linie około 562–566) i jak krok 7c dla dotyku.
2. Opcje: `a610=13 a610_zap=1 a610_smmu=1`. W logu ma się pojawić „kept for the system”. Wtedy
   `fb_gpu=1` naprawdę kopiuje klatki silnikiem 2D GPU, co odciąża CPU.
3. Mesa (freedreno): `tools/mk-mesa.sh` na hoście Proxmox (meson, ninja i python3-venv już
   zainstalowane, wpisane do INSTALLED.txt).
   - Pierwsze uruchomienie padło: `line 144: syntax error: unexpected end of file`. Do sprawdzenia
     CRLF albo ucięty plik w kopii userland.
   - Wynik: `libOSMesa.8.dylib` (około 15 MB) i `libredwood-gl.dylib` (`GL=1`, `src/eagl.c`).
4. Gdzie te biblioteki: obraz `root.apfs` ma 4 MB, a payload jest ograniczony do 64 MB. Do
   decyzji: wolumen systemowy na flashu (`build_flash_system.py`) albo `/var`.
5. `inject.c` (`opengl_es()`) ładuje GL tylko wtedy, gdy kernel trzyma GPU. Trzeba porównać FPS
   z rysowaniem programowym. README podaje 4–26 fps na GL z wcześniejszych testów. Uczciwie:
   może nie być płynnie i trzeba to zmierzyć.
6. Potem `a610_mhz` powyżej 745 (krokami, z logiem stabilności).

## 3. Aparat (osobny, największy projekt)

**Stan:**
- `bsd/dev/redwood_camera.c` jest dla POCO X5 Pro (inny SoC: yupik, PM8008, inne sensory).
- Na willow nie działa nic, ale część userland jest do wzięcia: `camsensor.py`, `camtuning.py`,
  ISP w `libredwood-media` (`src/camera_isp.c`) i podpięcie pod aplikację Aparat.

**Kroki:**
1. Z drzewa urządzeń i plików modułów (sekcja 0): który sensor jest na którym CCI, adresy,
   sekwencja zasilania, MCLK, GPIO resetu. Regulatory na willow to PMIC PM6125/PMI632, nie PM8008.
2. Pierwszy cel: najprostszy sensor (makro albo przedni). Zasilanie, MCLK, odczyt chip ID przez
   CCI (I2C aparatu, adresy trinket).
3. Strumień: CSIPHY, potem CSID, potem IFE (Spectra trinket), surowa klatka do pamięci.
4. Debayer i kolory przez istniejący `camera_isp.c`, potem podgląd w aplikacji Aparat (z GPU
   z etapu 2 będzie płynniej).
5. Potem główny aparat i reszta.

**Realnie:** kilka sesji. Pierwszy kamień milowy to „chip ID odczytany”, drugi to „jedna surowa
klatka”.

## 4. Wi-Fi (WCN3990)

Stan (README, „Wi-Fi: where it stands”): kernel uruchamia modem, podaje mu EFS (RMTFS) i plik
`wlanmdsp.mbn` (TFTP), a domena Wi-Fi (`msm/modem/wlan_pd`) wstaje. 1,6 ms później modem zgłasza
asercję w `platform_main.c:platform_main_task:230`. Zasilanie WCN3990 i dostarczanie przez TFTP
są wykluczone jako przyczyna.

Kroki:
1. Asercja. Podejrzani w kolejności:
   - region MSA (`wlan_msa_region@53300000`) nieprzypisany modemowi/WLAN przez TrustZone
     (hyp_assign). Linuksowy icnss robi to w ramach rozmowy WLFW;
   - `tms/pdr_enabled`;
   - kanały GLINK, które modem otwiera.

   Porównanie z Androidem: log z dmesg OrangeFoxa (icnss/wlfw) i lista zapisów icnss w źródłach
   ginkgo.
2. Rozmowa QMI WLFW (jak icnss): rejestracja wskazań, informacja o MSA, potem `msa_ready`, board
   data (`bdwlan` z /vendor), cal, `wlan_mode`. Testy kodowania WLFW są już
   w `tools/qmi-test/test_qmi.c`.
3. Ścieżka danych jak w ath10k/snoc: pierścienie CE w pamięci współdzielonej, HTT i WMI,
   skanowanie, łączenie WPA2 (supplicant po naszej stronie).
4. Strona iOS: interfejs sieciowy `en0` w IONetworking i DHCP.
   - Aplikacje (Safari, App Store) będą miały internet.
   - Przełącznik i lista sieci w Ustawieniach to osobny, trudny temat. iOS oczekuje tam sterownika
     Broadcom (Apple80211/wifid). Na początek nazwa sieci i hasło z pliku (`fw-wifi/network`,
     jak w `redwood_wifi.c`).
5. Krótsza droga do internetu w międzyczasie: USB (CDC-NCM, `usb=9`). Windows już widzi kartę,
   ramki przychodzą, ale nic nie wychodzi. Naprawa wysyłania plus udostępnianie internetu
   z komputera da sieć po kablu.

Realnie: najtrudniejszy z tych punktów. Krok 1 może zająć kilka sesji samego szukania.

## 5. Realistyczny poziom baterii

Stan: ten sam moment, trzy różne odczyty.

| Źródło | Odczyt |
|---|---|
| OrangeFox | 71% |
| Loader (protokół ładowarki UEFI) | 59%, w run 46: 46% przy 3882 mV |
| iOS | 41% |

Kernel bierze wartość z pamięci współdzielonej z loaderem (`battery_shared_pa`,
`redwood_battery.c`). SpringBoard pokazuje `kern.redwood.battery_soc` przez `inject_sb.c`.

Dlaczego Android/OrangeFox ma inną liczbę: na PMI632/PM6125 procent liczy w oprogramowaniu
linuksowy sterownik QGauge (`qpnp-qg`). Używa profilu baterii z drzewa urządzeń
(`qcom,battery-data`) i liczy prąd w czasie. Wynik zapisuje w pamięci SDAM PMIC, żeby przetrwał
restart. UEFI liczy po swojemu, z samego napięcia.

Kroki:
1. Najpierw diagnostyka. Ustalić, skąd iOS bierze 41%, skoro loader podaje 46–59% (zaokrąglenie,
   skalowanie pojemności w `RedwoodBattery.cpp`, nieaktualna wartość). Logować wszystkie źródła
   obok siebie co minutę.
2. Na starcie: loader czyta przez SPMI (kod SPMI już jest w loaderze, od restartu do recovery)
   ostatni procent, który QG zapisał w SDAM. Wtedy start iOS zaczyna od liczby z Androida/OrangeFoxa.
3. W trakcie pracy: liczenie ładunku z prądu z QG (rejestry prądu i napięcia PMIC). Korekta po
   napięciu spoczynkowym (OCV) z profilu baterii, wyciągniętego z drzewa urządzeń w sekcji 0.
4. Przy wyłączaniu (kod wyłączania już przechodzi przez loader): zapis procentu z powrotem do SDAM,
   żeby OrangeFox pokazywał to samo.
5. iOS: stan ładowania, „100% i podłączony”, ostrzeżenie o niskiej baterii, zgodne z kernelem.

Ryzyko: małe. Same odczyty, plus zapis do SDAM w tym samym formacie, którego używa QG.

## 6. USB: sieć i konsola po kablu (NA START, przed wszystkim innym)

Po co: dziś każdy test to zapisanie flasha w OrangeFoxie, restart do iOS i z powrotem do
OrangeFoxa po log. Z USB widać log na żywo, można wejść na konsolę iOS i podmieniać pliki bez
restartu. To przyspieszy każdy z pozostałych punktów.

Stan (README): `usb=9`, DWC3 i QUSB2 napisane od zera. Windows widzi „Redmi Note 8T (iOS)”
(1209:0001) i podpina UsbNcm, ramki od Windows przychodzą, ale nic nie wychodzi i `en0` nie ma
adresu.

Kroki:
1. Ścieżka nadawania CDC-NCM: bulk IN, format NTB16 (nagłówek NTH16, NDP16), zakończenie
   transferu, przerwania punktu końcowego IN.
2. Adres: statyczny po obu stronach (np. 172.20.1.1 i 172.20.1.2). Potem ewentualnie mały serwer
   DHCP po stronie telefonu.
3. Konsola: najpierw prosty serwer telnet/nc z `/bin/sh` (jest w `userland/src`?). Potem SSH
   (dropbear albo openssh z bootstrapa), klucz z `~/.ssh/id_ed25519.pub`.
4. Kanał logu: `log stream`/`syslog` po TCP. Logdump zostaje jako zapas.
5. Opcjonalnie internet z komputera przez udostępnianie połączenia w Windows (ICS) na tej karcie.

Willow ma inne adresy niż redwood (USB w SM6125: DWC3 @ 0x4e00000, QUSB2 PHY). Do sprawdzenia,
czy `usb=9` już ma adresy dla willow.

## 7. Reszta (w tej kolejności, bez przesady)

1. **Data i godzina:** logi iOS mają daty z 1970. Przy starcie odczytać RTC z PM6125
   (peryferium RTC przez SPMI, kod SPMI jest w loaderze) i ustawić zegar kernela. Potem
   ewentualnie NTP, kiedy będzie sieć. Naprawia certyfikaty HTTPS, kalendarz i przypomnienia.
2. **Ekran blokady i usypianie:**
   - przycisk zasilania ma gasić ekran i blokować. W run 43 przez 6 minut nie zarejestrował ani
     jednego naciśnięcia, więc najpierw sprawdzić, czy `buttons` widzi przycisk w iOS;
   - automatyczna blokada, wygaszanie panelu (NT36672A: display off/sleep in, podświetlenie na 0)
     i wybudzanie.
3. **Jasność:** suwak w Centrum sterowania i w Ustawieniach. Podświetlenie WLED w PMI632 (albo
   DCS 0x51 do panelu), podpięte pod usługę jasności backboardd.
4. **Reszta aplikacji i Centrum sterowania:**
   - aplikacje są w `/Applications` (Kalkulator, Notatki, Zdrowie...), więc problem leży w tym,
     co SpringBoard pokazuje. Zrzut ekranów i biblioteki aplikacji, porównanie z bazą lsd;
   - krzywe Centrum sterowania: ekran 360×780 pt nie pasuje do żadnego iPhone'a. Tryb
     „iPhone 12 mini” (375×812 pt, render 1125×2436, skalowany na panel 1080×2340).
5. **Dźwięk:** głośnik, słuchawki, mikrofon. Na willow: kodek w PM6125/WCD937x i ADSP (inne niż
   redwood). Najpierw głośnik (wzmacniacz, ścieżka ADSP), potem reszta.
6. **Wibracje:** silnik na willow (sprawdzić w drzewie urządzeń: haptyka PMI632 albo osobny
   układ), podpięty pod usługę haptyki iOS.
7. **Czujniki:** akcelerometr i żyroskop (obracanie ekranu), zbliżeniowy (gaszenie przy uchu),
   światła (auto-jasność). Na willow pewnie przez SSC/sensor hub w ADSP, czyli sporo pracy.
   Najpierw akcelerometr.
8. **Bluetooth:** WCN3990 przez UART HCI. Zależy częściowo od Wi-Fi, bo to ten sam układ.
9. **Czas pracy na baterii:** usypianie rdzeni (PSCI CPU_SUSPEND), wygaszanie ekranu po
   blokadzie, niższe taktowanie przy bezczynności. Ma sens po punktach 2 i 1 z sekcji 1 (Gold).

Pominięte: czytnik linii papilarnych (iPhone X, którego udajemy, ma Face ID, nie Touch ID), sieć
komórkowa i SMS, NFC.

## Zrobione poza planem (2026-12-09)

- Numer seryjny: `REDMI8T` (MLB `REDMI8TWILLOW`) zamiast POCO; `xnuloader/loader.c`, tylko dla
  willow.
- Wyłączanie i restart z iOS: działa. `/var` zapisuje się przy wyłączaniu (`var_store` na SIGTERM).
