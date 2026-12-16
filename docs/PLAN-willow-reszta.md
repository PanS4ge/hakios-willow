# Willow: co zostało (plan od 2026-12-10)

Kolejność ustalona z użytkownikiem 2026-12-10. Robimy po kolei. Każdy punkt jest zamknięty dopiero po
sprawdzeniu na telefonie (zrzut ekranu albo log). Plan zajmie więcej niż tydzień.

Stan wyjściowy:
- działa: ekran z blitem GPU, dotyk, przyciski, ekran blokady, zegar (RTC PMIC + offset), wskaźnik baterii,
  rdzenie Gold 2016 MHz, GPU 950 MHz, eMMC, sieć i internet przez USB, Sileo z Procursus;
- telefon nie ma być „main” (nie przesadzać).

Narzędzia i zasady:
- flash `boot`, potem normalny restart, nigdy `fastboot boot`;
- `tools/willow-image.sh` buduje obraz, `tools/willow-cycle.sh [--loader]` go wgrywa;
- przed `rcon reboot` trzeba zrobić `var_store save`.

## 1. Safari nie wyświetla stron  ← ZROBIONE (11.12, run 90)

Przyczyna (wspólna z punktem 2): foldery kontenerów systemowych w /var straciły ACL.
- containermanagerd zakłada `/var/containers/Data/System/*/{Library,Documents,tmp}` i
  `/var/containers/Shared/SystemGroup/*/...` z trybem 000, właściciel nobody (−2), a demona wpuszcza ACL
  (atrybut `com.apple.system.Security`);
- var_store zapisywał ten atrybut, ale przy odtwarzaniu `setxattr` po nazwie dostaje EPERM
  (ustawić go może tylko zadanie z uprawnieniem; root może go jedynie czytać), więc po pierwszym
  restarcie wszystkie 74 foldery zostały z trybem 000 bez ACL;
- naprawa ręczna 11.12: `chown 501:501` + `chmod 0777` na 74 folderach, zapisane var_store;
- naprawa trwała: var_store odtwarza ACL przez `chmod_extended` (syscall 282) po zamianie kolejności
  bajtów (atrybut jest big-endian, chmod_extended chce host order); test `acltest` na telefonie:
  bez ACL mobile dostaje EACCES, z ACL wchodzi, setxattr po nazwie = EPERM, chmod_extended = OK;
- Safari renderuje stronę i wykonuje JavaScript (strona testowa z PC 192.168.137.1:8080).

Zostaje: internet. Usługa udostępniania internetu w Windows (SharedAccess) jest zatrzymana, więc
telefon widzi tylko PC (Safari: „server stopped responding”). Po jej włączeniu sprawdzić example.com.

## 2. mobileactivationd zjada CPU  ← ZROBIONE (11.12, run 90)

- crashował co ~10 s celowo: `__os_crash("Failed to create data ark.")`, bo `-[DataArk initWithPath:]`
  nie mógł założyć `Library/internal/data_ark.plist` w swoim kontenerze
  (`mkdirat .../5B266104-.../Library/internal` = EACCES), patrz punkt 1;
- po naprawie uprawnień: 0 crashy, 0% CPU, plik `data_ark.plist` powstał;
- NIE dawać go do DENY w `userland/mkjobs.py`: bez niego lsd pyta o niego co 5 s i ekran domowy
  nie przychodzi (Run 40);
- narzędzia: boot-arg `systrace=1 systrace_name=NAZWA` (nieudane wywołania jednego procesu, p_comm
  do 15 znaków, tu „mobileactivation”), usertrap wypisuje krytyczne wyjątki wszystkich procesów.

## 3. Płynność  ← ZAMKNIĘTE (11.12): skala 2 domyślna; własny scanout odłożony jako nieopłacalny

Decyzja 11.12: przy skali 2 sterownik ekranu to ~4 ms na klatkę (razem z kopią na panel), czekanie na
GPU ~6,7 ms; kopia w jednym przejściu (własny scanout w MDP) dałaby najwyżej 1–2 ms za cenę kilku cykli
z ryzykiem czarnego ekranu (rejestry SSPP/CTL). Wąskim gardłem jest GPU. Tryb Mesa (GMEM/sysmem) –
też niepewny zysk. Oba pomysły zostają opisane niżej na przyszłość.

ZROBIONE 11.12: `fbscale=2` w `tools/willow-cmdline.txt` (domyślnie), układ jak przy skali 3.
- przewijanie: sterownik 4–5 ms na klatkę (było ~12), w ruchu 70–85% odstępów < 18 ms (60 kl./s),
  połowa < 17 ms, 95% < 35–38 ms (było 63–65); obraz trochę miększy (750 × 1624 powiększane 1,44×);
- `userland/src/willow_scale.c` (z `etc/rc` przed launchd) ustawia w cache MobileGestalt wszystko
  o ekranie wg `fbscale`: CacheData @3032 skala (float), @3024 pitch (458 / 305); CacheExtra:
  ArtworkTraits.ArtworkDeviceScaleFactor, MainScreenCanvasSizes (`ybGkij…`, 2 double),
  opis ekranu `oBbtJ8x+…` (24 B: szer., wys., pitch u32, skala float, 0, -1). Cache był zapisany przy
  starym ekranie 1080 × 2340 (pitch 439) i iOS brał z niego `main-screen-width/height` = natywny
  rozmiar → przy skali 2 „natywna skala” 2,88 i pasek stanu 1,5× za duży;
- pasek stanu: `willow_scale` wpisuje `_UIStatusBarVisualProvider_Split1125` (iPhone X) do
  `/var/mobile/Library/Preferences/.GlobalPreferences.plist`; `sb_statusbar=1` (Split1080, 12 mini)
  USUNIĘTE z linii poleceń (przy skali 2 dawał godzinę i baterię 1,5× za duże);
- tapety iOS są tylko dla `375w-812h@3x~iphone` → przy skali 2 czarne tło; `build_root_apfs.py` robi
  bliźniaki `…@2x~iphone.wallpaper` (Wallpaper.plist z klasą @2x + linki do animacji .ca),
  `init.c` (`willow_wallpapers_2x`) nakłada je unią bindfs na `Collections/*/Wallpapers` (tylko przy
  fbscale=2; w działającym systemie mount zwraca EPERM, więc tylko z init);
- menu loadera: nowa pozycja 2 „iOS 16.5 – ostro” (podmienia `fbscale=2` na `fbscale=3`, ta sama
  długość linii); numery pozostałych przesunięte (3 verbose … 7 wyłącz). Na telefonie przeszło
  domyślne uruchomienie; samego wyboru „ostro” nie dało się sprawdzić zdalnie (klawisze głośności).

(pomiary 11.12, runy 90–97, przed skalą 2:)

Stan: przewijanie ekranu domowego 35–43 kl./s, sterownik ekranu ~12 ms na klatkę (z tego ~7 ms czeka na GPU),
95% odstępów poniżej 63–65 ms, najdłuższe ~80 ms. Pomiar: `swipetest` (6 par przesunięć stron, linie
„frames in” z dmesg) albo `touch_lat=1` + `tools/frames.py` na logu przebiegu (linie `tl:` idą do logu
loadera, nie do dmesg; log trzyma koniec przebiegu, więc przesuwać tuż przed restartem).

Ustalone:
- wąskie gardło to GPU: w wolnych klatkach draw (CPU CoreAnimation + Mesa) 5–14 ms, gpu (SwapEnd → gotowe)
  27–55 ms, copy (na panel) 14–20 ms. Jedno GPU robi render 1125 × 2436 i dwie pełnoekranowe kopie na
  klatkę: lustro eagl (blit_targets) i kopię na panel ze skalowaniem w dwóch przejściach parzystości
  (wiersz panelu 4320 B nie jest wielokrotnością 64);
- `fb_gpu=0` (kopia procesorami, 3 wątki): 48 ms na klatkę, 20 kl./s, gorzej (CPU czyta pamięć GPU wolno);
- `glblit=0` (rysowanie wprost w powierzchnię): 20–34 kl./s, gorzej;
- `fbscale=2` (2 px na punkt): 44–46 kl./s, 95% odstępów < 36 ms, sterownik 7–8 ms, ALE iOS dalej ma
  skalę 3 z MobileGestalt, więc UI jest 1,5× za duże (ikony nachodzą); wymagałoby main-screen-scale=2;
- tylko duże rdzenie: NIE zmierzone naprawdę (argument został ucięty, patrz niżej); `hw.nperflevels` = 1,
  jądro nie ma harmonogramu big.LITTLE (brak __AMP__ dla tej platformy); przy GPU jako wąskim gardle
  raczej mała szansa na zysk;
- backboardd padał przy przewijaniu: przepełnienie `said[600]` w `frame_functions` (eagl.c,
  `used += snprintf` bez przycięcia) nadpisywało `formats[]` i `strlen` dostawał wskaźnik ze sterty.
  Naprawione makrem APPEND we wszystkich 26 miejscach, zbudowane na Proxmox (/root/willow-build/gl),
  gl-willow/libredwood-gl.dylib podmieniony;
- linia poleceń jądra ma 607 znaków (BOOT_LINE_LENGTH 608, loader dokleja ~118 swoich); runy 90–93
  traciły końcówkę (backlight_level, rtc_offset, argumenty eksperymentów). Skrócone (bez podwójnego
  `bootcpu=1 core=1`, bez `cs_debug=1`, `systrace_name=-`), `willow-image.sh` przerywa przy przekroczeniu.
  Zapas: 13 znaków. Na dłuższą metę: większy BOOT_LINE_LENGTH w loaderze i pexpert/arm64/boot.h.

Następne kroki (od najbardziej obiecującego):
- własny bufor scanoutu w MDP z wierszem 4352 B (SSPP_SRC0_ADDR, SSPP_SRC_YSTRIDE0, CTL flush; MDSS pod
  0x0ae00000, intf1 0x0ae36000): kopia na panel w jednym przejściu, a z dwoma buforami przełączanie
  w vsync (bez tearingu, bez czekania na kopię); najpierw sonda tylko-do-odczytu, które SSPP skanuje
  bufor z UEFI;
- skala 2 z poprawną skalą w MobileGestalt (hook MGCopyAnswer w libredwood), jako opcja „płynniej,
  mniej ostro”;
- tryb renderowania Mesa (GMEM vs sysmem) dla scen CoreAnimation.

## 4. Jasność, wygaszanie ekranu, wibracja  ← ZROBIONE (jasność i wygaszanie runy 1004–1005, wibracja 11.12 run 1019)

- jasność: KTD3137 na I2C 0x36 (GPIO4 SDA, GPIO5 SCL, bit-bang w jądrze), id 0x18; rej. 0x02 tryb
  (0xC9 wł., 0x98 wył.), 0x04 = bity 2:0, 0x05 = bity 10:3 (zatrzaskuje). LPG PM6125 pod UEFI
  nieskonfigurowany, PWM nie gra roli. Jądro: `kern.redwood.backlight` (0–2047), `ktd_peek/poke`,
  boot-arg `backlight_level=1600`. Suwak (11.12): CoreBrightness szuka usługi klasy `AppleARMBacklight`
  z `backlight-control` = tak i czyta zakres z `IODisplayParameters` → `brightness` {min, max, value}
  (opcjonalnie kalibracja: backlight-marketing-table, user-accessible-max-nits…). Bez niej
  `BKSDisplayBrightnessIsBrightnessLevelControlAvailable()` = 0 i suwak nic nie robi. Jądro ma
  teraz taką usługę (`willowPublishBacklight` w MiniIOMobileFramebuffer.cpp → `willow_backlight_level`
  w redwood_battery.c; przy zgaszonym ekranie tylko zapamiętuje). DZIAŁA (run 1004–1005): suwak
  w Centrum sterowania zmienia podświetlenie, blokada gasi (KTD 0), wybudzenie przywraca.
  CoreBrightness (z backboardd) wysyła `brightness` = położenie suwaka × 65536 (liniowo), do tego
  backlight-level, brightness-nits(-cap), DisplayBrightnessSliderPosition, DisplayBrightness, FadePeriod,
  CompensationTweak (tylko logowane). Krzywa: KTD = 12 + pozycja² × 2035 (połowa suwaka ≈ 21% prądu,
  dół = 12, słabo świeci). Własny program bez uprawnienia nie ustawi jasności przez
  BKSDisplayBrightnessSet (backboardd odmawia; dostępność = 0) – to normalne;
- wygaszanie: ZROBIONE. `backlight_follow=1`: selektor 12 IOMFB (RequestPowerChange, 0 = wył.,
  1 = wł.) gasi KTD (jasność 0, tryb 0x98) i przywraca poziom; po blokadzie prąd ~61 mA;
- wibracja: ZROBIONE (11.12, runy 1019–1020). Silnik ERM na regulatorze PMI632 0x5700 (SPMI PPID 0x357):
  typ 0x15, podtyp 0x7e, VSET 3000 mV (0x5740/0x5741), włącznik EN_CTL 0x5746 bit 7. Jądro
  (`redwood_battery.c`, wątek willow_extras): `pm_write` dopuszcza teraz też te trzy rejestry; węzeł
  `/dev/redwood-haptic` (nazwa z redwooda) bierze próbki int16 z wtyczki audio; silnik włączony, póki
  przychodzą głośniejsze niż 1000/32767 (min. 40 ms, maks. 1 s ciągiem, potem tyle samo przerwy); bez
  haptyki wątek śpi (msleep, zero odpytywania). Test: `sysctl -w kern.redwood.willow_vibrate=1000`
  (1 s, EN_CTL czytany w trakcie = 0x80, po = 0); odczyt = liczba włączeń;
  `kern.redwood.willow_haptic_frames` = próbki od iOS;
- haptyka iOS → silnik DZIAŁA (run 1020): długie przytrzymanie ikony dało 3328 próbek i jedno
  włączenie (tryb edycji ikon). Warunek: wtyczka audio HAL `RedwoodAudio.driver` – na willow jej
  NIE BYŁO (nigdy niezbudowana; init montuje `/redwood/hal` na /System/Library/Audio/Plug-Ins/HAL,
  a build_root_apfs.py dodaje tam dowiązanie tylko, gdy wtyczka jest w lib/). Teraz: zbudowana na
  Proxmoxie (`/root/willow-build/audio`, xnu-clang -bundle), kopia w `willow-hackios-userland/audio-willow/`,
  build_root_apfs.py wkłada ją do lib/RedwoodAudio.driver (AUDIO=0 pomija). mediaserverd stabilny.

## 5. Bateria  ← ZAMKNIĘTE (11.12): 65 mA przy zablokowanym ekranie (było ~320), coreduetd w spoczynku

W ciągu jednego wieczoru spadło ok. 50%, nawet na USB. Podejrzani:
- podświetlenie nigdy nie gaśnie;
- rdzeń 0 z loaderem kręci się w pętli (mailbox UFS, UEFI żyje);
- Gold, GPU i DDR zawsze na maksimum, bez DVFS i bez idle;
- pętla mobileactivationd;
- zbyt mały prąd ładowania z USB.

Do zrobienia: pomiar prądu przed i po każdej zmianie, WFI na rdzeniu 0, obniżanie zegarów w spoczynku,
gaszenie ekranu, wyższy prąd ładowania (ICL PMI632).

Ustalenia z 10.12 wieczorem (run 85):
- port USB tego komputera daje ok. 250 mA: AICL PMI632 zszedł z 500 do 250 mA (rejestr 0x1108 = 5),
  Linux w OrangeFox tak samo; na tym porcie telefon nie ładuje się nawet w OrangeFox (−80 mA netto).
  Ładować z ładowarki sieciowej albo z portu z tyłu PC krótkim kablem;
- procent w iOS był zawyżony: iOS 15%, Linux 4% (OCV 3651 mV). Loader liczy teraz ładunek z poprawką
  w stronę napięcia ogniwa (OCV = V + I × 140 mΩ, tabela soc_from_ocv), mocniej poniżej 15%;
- podświetlenie: hipoteza z LPG okazała się błędna (LPG nieużywany), patrz punkt 4;
- loader: core0_wfe=1 (rdzeń 0 śpi w WFE, event stream co 6,7 µs, jądro robi SEV po żądaniu UFS),
  log rejestrów ładowarki (schg_watch), kern.redwood.battery_charger_regs;

Ustalenia z 11.12 (run 88–90):
- prąd od jasności (mA z baterii, szum duży): 2047 → 312–426, 1800 → ~194, 1600 → ~136,
  1000 → 91, 0 → 81; domyślnie 1600;
- ładowanie stawało po ~2 min: UEFI uzbroił watchdog ładowarki PMI632 z „bite wyłącza ładowanie”
  (0x1653 = 0x8c, 0x1651 = 0x62), a po note_seconds=120 zdarzenia timera UEFI stają, więc nikt go nie
  głaskał i stan ładowarki (0x1006 bity 2:0) szedł na 7 (DISABLE);
- naprawa: loader głaszcze watchdog w każdym charger_poll (co 5 s), zapis 0x01 do
  BARK_BITE_WDOG_PET = MISC + 0x43 = 0x1643 (SID 2); po 3 min stan 3 (FULLON), charging=1;
- na porcie tego PC AICL i tak daje 250 mA, więc na kablu z PC telefon dalej powoli się rozładowuje;
- `kern.redwood.battery_charger_regs`: bajt0 = 0x1310 (wtyczka), bajt1 = AICL (×50 mA),
  bajt2 = stan ładowarki, bajt3 = ICL max.

ZROBIONE 11.12 (run 99–100): coreduetd. Ślad wywołań (systrace=2): co ~30 ms pytanie od dasd
(proc_info pid 48), potem fileporty z biomed i czytanie tych samych segmentów Biome w kółko. Odłożone
na bok `Library/Biome` i `Library/DuetActivityScheduler` (stan z przebiegów z zegarem 1970) do
`/var/mobile/Library/Willow-1970-bak` (+ `CoreDuet/Knowledge-1970-bak`): coreduetd 1,7 s CPU
w kilka minut (było ~53 s/min), pobór przy zgaszonym ekranie 72 mA (było ~320 mA). Kopie zajmują
~40 MB RAM-owego /var: do usunięcia, gdy wszystko zostanie sprawdzone.

Ustalenia z 11.12 rano (run 98–99), wcześniejsze:
- coreduetd stale ~53 s CPU na minutę (jądro: „caught burning CPU”), do tego biomed ~5 s i dasd ~4 s na
  minutę; przy zgaszonym ekranie telefon bierze ~320 mA netto mimo kabla z PC. W runie 90 (14 min po
  starcie) go nie było na liście, więc zaczęło się później;
- podejrzenie: runy 90–93 miały ucięty `rtc_offset`, zegar liczył od 1970-01-01 00:00 i zdarzenia
  z tamtych przebiegów mają daty z 1970 (knowledgeC.db: 50 z 96 zdarzeń); odłożenie knowledgeC.db do
  `CoreDuet/Knowledge-1970-bak` NIE pomogło (nowa baza, dalej 53 s/min);
- Biome (37 MB): 19 strumieni ma segment o nazwie „0”, 6 ma nazwy z 2026; sprawdzić, czy to
  ślady z 1970 (odłożyć `Library/Biome` na bok jak knowledgeC i zrestartować), albo
  `systrace=1 systrace_name=coreduetd` i zrzut stosu wątku, który pali CPU.

- 11.12 (run 1018): autozapis var_store co 600 s zamiast 180 s (`com.redwood.varstore.plist`). Pomiar:
  każdy zapis pisze ~91–101 tys. bloków po 4 KB (~370–410 MB) do eMMC, choć zmienia się ~10–30 plików,
  bo archiwum to jeden strumień, a zmiana przesuwa wszystko za nią; w 10 min zmienia się ~600 plików
  rozsianych po całym /var (db, mobile/Library: Spotlight, Preferences, Caches), więc kolejność nie
  pomoże. Pomogłoby dopiero zapisywanie samej różnicy (stałe miejsca plików w slocie) – na później.
  Do zrobienia: pomiar CPU w spoczynku (ps co kilka minut, `scratchpad/psdelta.py`).
- 11.12 (runy 1018–1019): CPU w spoczynku (ps, 14:53 → 15:00, ~6 min przy zablokowanym ekranie):
  razem 9,5 s CPU = ~2,5% jednego rdzenia, z czego 4,7 s to jeden autozapis var_store; reszta:
  SpringBoard 1,9 s, dasd 0,5, backboardd 0,5, nsurlsessiond 0,4, launchd 0,2, każdy inny ≤0,15 s.
  Widżety (Calendar/ScreenTime/GCWidgets), chronod, PosterBoard, healthd ruszają tylko przez pierwsze
  minuty po starcie i potem milkną → nic nie wyłączałem, nie ma czego (wyłączanie usług ryzykuje
  bardziej niż daje). Wtyczka audio (pkt 4): w krótkim pomiarze po jej dodaniu mediaserverd
  nie był w czołówce (<0,2 s na 10 s) – do potwierdzenia dłuższym pomiarem.
- 11.12 (po runie 1021): **prędkość rdzeni wg obciążenia** (`redwood_osm.c`, wątek „willow: the
  cores' speed”). Dotąd Silver stał na 1804 MHz, a Gold na 2016 MHz cały czas, także przy zablokowanym
  telefonie. Teraz, 90 s po starcie, co 100 ms (ekran zgaszony: 500 ms) patrzy na najbardziej zajęty
  rdzeń (`processor_cpu_load_info`) i ustawia wiersz OSM obu klastrów (napięcie OSM dobiera sam):
  ≥60% → od razu limit; ≤30% przez 300 ms → wiersz niżej (przy zgaszonym ekranie od razu).
  Limity: ładowarka i ekran włączony → 1804/2016 MHz; bateria i ekran włączony → 1420 MHz
  (`kern.redwood.willow_cpu_battery_mhz`); ekran zgaszony → 1017 MHz (`willow_cpu_dark_mhz`).
  Dolna granica: Silver 614 MHz przy włączonym ekranie, 288 MHz przy zgaszonym; Gold co najmniej 652
  MHz (wiersz 0 to jego źródło GPLL0). `kern.redwood.willow_cpu`: 0 wg obciążenia, 1 zawsze max
  (jak dawniej), 2 zawsze limit baterii. Odczyt: `willow_cpu_mhz`, `willow_cpu_gold_mhz`,
  `willow_cpu_busy`, `willow_cpu_changes`. Sprawdzone: w spoczynku 614/652 MHz; przy przesunięciu
  ekranu domowego 1804/2016 MHz po 200 ms, trzyma się przez animację, potem schodzi co 300 ms; po
  zgaszeniu ekranu 1017 → 288 MHz w ~3 s. Prądu jeszcze nie mierzyłem (telefon wisiał na USB):
  do zrobienia na baterii, `kern.redwood.battery_*` przed i po.

## 6. Sileo: pakiety po restarcie i instalator IPA  ← ZROBIONE (11.12, runy 1006–1008)

- pakiety Sileo zostają po restarcie: var_store pakuje do tego samego archiwum co /var drugie drzewo,
  `/private/preboot/jb-rw` (zapisywalny prefiks, osobny ramfs; LaunchServices rejestruje aplikacje tylko
  z /private/preboot, nie z /private/var), pod nazwą `willow-jb-rw/`, a przy odtwarzaniu wraca je na
  miejsce, na graft, który init właśnie zrobił (plik w archiwum zastępuje dowiązanie do obrazu, nie
  idzie za nim). Bindfs w naszym jądrze jest tylko do odczytu, więc podpięcie z /var odpadło.
  Sprawdzone: nowy plik i podmieniony plik bootstrapu przetrwały restart;
- instalator IPA: TrollStore 2.1.1 (github.com/opa334/TrollStore, TrollStore.tar, gzip – w bootstrapie
  nie ma gzipa, rozpakowane na PC) zainstalowany przez `trollstorehelper install-trollstore`; ldid
  (github.com/opa334/ldid v2.1.5-procursus7-new) przez `trollstorehelper install-ldid` (inaczej błąd
  173); TrollApps 2.3 (sklep z IPA) przez `trollstorehelper install`. Obie aplikacje działają i są po
  restarcie (leżą w /var/containers/Bundle, który var_store zapisuje). IPA instaluje się z TrollStore
  („+”) albo przez TrollApps (potrzebny internet w telefonie);
- uwaga: rcon nie rozwija `*` w ścieżkach – do globów uruchamiać przez /var/jb/bin/sh;

Pierwotne notatki:

- dziś `/var/jb` to kopia w RAM (`jb-rw`), więc instalacje znikają po restarcie;
- pomysł: zapisywać zmiany prefiksu jak var_store;
- prefiks: `jb.apfs` = kontener 3 partycji system od bajtu 2499624960;
- instalator IPA („Aurora Store dla iPhone'a”): AppSync Unified + instalator IPA z repozytoriów Sileo
  albo coś TrollStore-podobnego;
- każde pobranie wymaga zgody użytkownika (nazwa, źródło, rozmiar);
- App Store/iCloud/Apple ID są niemożliwe (brak Secure Enclave/FairPlay).

## 7. Wi-Fi i Bluetooth

**Kolejność ustalona z użytkownikiem 16.12:** najpierw Wi-Fi do końca (SSID i hasło w Ustawieniach, żeby
dało się instalować aplikacje), **zaraz potem wracają kamery** (`docs/willowcam.md`, krok 1). Źródła do W3
(linux-7.0.14.tar.xz, freebsd-15.1-src.txz) pobiera na Proxmoxie `xnu-deps/build/ath11k/willow-fetch.sh`;
wynik jest w `willow-fetch.rc` obok (0 = suma się zgadza).

Szczegóły w `docs/willow-driver-research.md`.
- Wi-Fi WCN3990 (ath10k snoc, firmware w modemie):
  - **16.12: FIRMWARE GOTOWE** (`FW_READY`, stoi ponad 60 s); szczegóły niżej. Brakuje sterownika
    (ath10k: pierścienie CE, HTC, WMI), czyli etapów W3–W7 z raportu;
  - referencja: ginkgo-mainline-linux;
  - szacunek: 7–12 sesji;
- Bluetooth: WCN3990 po UART 0x4c90000; strona iOS jest niepewna (iOS oczekuje Broadcoma).

Research 11.12 (Haiku + sprawdzone przeze mnie w źródle):
- DZIAŁAJĄCE Wi-Fi na ginkgo (ten sam SoC i płyta): github.com/Huabin1010/ginkgo-mainline-linux,
  `docs/ginkgo-wifi-complete-2026-08-18.md` (pobrane i przeczytane). Bez rmtfs + tqftpserv + pd-mapper
  WLFW nie powstaje (to mamy). Ich zapis, co psuło firmware po pojawieniu się WLFW (na później):
  MSA 0x53300000 tylko 1 MB (2 MB → awaria ~50 ms po CAP); BEZ qcom,msa-fixed-perm (→ awaria ~11 ms
  po CAL); na każde CAL_DOWNLOAD_IND odpowiedzieć pustym pobraniem, potem CAL_REPORT; HOST_CAP
  bdf_support=1, cal_filesys_support=1, cal_done=0; własny wlanmdsp.mbn telefonu (HL.3.0.2), BDF
  telefonu jako board.bin (nie board-2.bin); nie wysyłać thermal quiet mode; nie tworzyć self-peera STA.
- H4/H5 z ginkgo ODRZUCONE bez wgrywania (11.12, dt telefonu `out/collect/willow-dt.txt`):
  - fabryczny `qcom,rmtfs_sharedmem@0`: reg 0 (adres dynamiczny), client-id 1, `qcom,guard-memory`,
    BEZ `qcom,vm-nav-path` → przydział HLOS + MSS_MSA jak u nas; stały adres i NAV to konwencja
    mainline sm6115, nie willow (jedyna różnica: strony ochronne 4 KB wokół bufora – raczej bez znaczenia);
  - L8 vdd-cx-mx: dt `qcom,vdd-cx-mx-config = <640000 640000>` = nasze 640 mV; LDO wysyłamy w trybie
    HPM (lsmd 7), więc tryb zasilania też odpada;
  - H1 (OPEN_ACK dla obcych kanałów GLINK) prawdopodobnie też odpada: w Linuksie (qcom_glink_native.c,
    master) `qcom_glink_rx_open()` NIE wysyła OPEN_ACK; robią to tylko create_local/create_remote, czyli
    kanał musi mieć sterownik. Działające ginkgo zostawia więc DS/DATA bez odpowiedzi, tak jak my;
  - następny sensowny krok: jeden start z mss_step=11 i pełnym śladem (QRTR NEW_SERVER/lookup, locator,
    servreg, TFTP, GLINK) w oknie ±5 ms wokół UP `wlan_pd`; albo log z Androida tego telefonu;
- ŚLAD 11.12 (run 1021, mss_step=11, linie modemu z ms od startu jądra, `out/wifi-trace-1.txt`):
  - 25,82 s QRTR gotowe → RMTFS przydzielony przez TZ (0) → 5 zasilań radia ON → SERVREG słucha
    wlan_pd (UNINIT) → nasze usługi ogłoszone (25,87 s);
  - modem otwiera modemst1/modemst2/fsg (RMTFS), pyta lokator o tms/pdr_enabled, tms/pddump_disabled
    (0 domen), avs/audio (0), tms/servreg (2), kernel/elf_loader (1); zapisuje server_check.txt,
    szuka ota_firewall/ruleset (brak); ogłasza ~40 usług QMI; otwiera kanały GLINK DS/DATA1–4/DATA11,
    apr_voice_svc, apr_apps2, LOOPBACK_CTL_MPSS (bez odpowiedzi);
  - 26,494–26,500 s: trzy odczyty TFTP wlanmdsp.mbn (2× zapytanie o rozmiar, raz całość 3 720 220 B);
  - 27,659 s: SERVREG „wlan_pd UP” (potwierdzone), usługa 0x33 instancja 3 się pojawia;
  - 27,660 s (1,1 ms później): asercja `qmi_platform … platform_main.c:platform_main_task:230`;
  - przez 1,16 s między wczytaniem obrazu a UP domena NIC od nas nie chce (żadnego pytania lokatora,
    TFTP, QRTR) → firmware pada na własnej inicjalizacji, nie na naszej odpowiedzi;
  - obszar MSA 0x53300000 (2 MB, `wlan_msa_region`, no-map) leży w RAM-ie „type 0” mapy UEFI, poza
    oknem iOS (od 0xa2000000) → iOS go nie nadpisuje;
  - dalej: porównać z logiem Androida/OrangeFox (dmesg icnss + `/sys/kernel/debug/icnss/stats`) –
    czego HLOS dostarcza PRZED UP (np. SMP2P do wlan, zegar RF/XO, SMMU SID 0x80 z `iommus`);
- **ROZWIĄZANIE 16.12 (runy 1025 i 1026):**
  - przyczyna: elementy SMP2P były zamienione. Nasz do modemu to 428 (427 + numer procesora), modemu do
    nas 435 (`qcom,smem = <435 428>`: pierwszy jest PRZYCHODZĄCY). Zajmowaliśmy element modemu, więc
    SMP2P nigdy nie działało;
  - dowód w samym firmware (`wlanmdsp.mbn`, deasemblacja): `platform_main_task` woła `smp2p_user_init`
    i `smp2p_create(…, 0 = APPS, "wlan")`, a gdy któraś zwróci błąd, skacze do asercji z linii 230;
  - po poprawce (mss_step=11): modem zgłasza „ready”, pojawia się wpis `wlan`, WLFW 0x45 jest na QRTR;
  - mss_step=12 (`willow_wlan.c`) prowadzi rozmowę w kolejności Androida (odczytanej z `cnss-daemon`
    i icnss tego telefonu): IND_REGISTER → MSA_INFO → MP_ASSIGN → MSA_READY → CAP → BDF → CAL_REPORT.
    Wszystko przyjęte; `FW_READY` 2,9 s po CAL_REPORT; po 60 s firmware nadal jest;
  - chip 0x120, rodzina 0x4007, SoC 0x40670000, firmware 0x30218290 (2021-06-03), board_id niepodane (= 0xff);
  - BDF: dla 0xff `cnss-daemon` patrzy na `androidboot.hwversion`: 1.*/2.* → `bdf_c3j.bin`, 18.*/19.* →
    `bdf_c3x.bin`, inne → `bdwlan.bin`. Ten telefon to 18.39.0, czyli `bdf_c3x.bin`;
  - HOST_CAP nie był potrzebny (Android go nie wysyła; `wlan_hostcap=1` go dodaje). Żądania plików
    kalibracji (0x28) nie przyszły;
  - modem z `mss_step` bierze prąd i nie jest jeszcze usypiany, dlatego nie ma go w zwykłej linii poleceń;
- nie znaleziono nigdzie opisu asercji platform_main_task:230 ani sterownika WCN3990 spoza Linuksa
  (Windows/BSD) do wzięcia; bugzilla.kernel.org #217748 (sm6115 WCN3990) otwarty.
- Bluetooth: firmware qca/crbtfw21.tlv + qca/crnv21.bin (linux-firmware), inicjalizacja jak hci_qca;
  nikt publicznie nie podłączył bluetoothd iOS do kontrolera innego niż Broadcom – ścieżka niepewna.

## 8. Na koniec: dźwięk, czujniki, kamera

- przeszukać GitHub (inne telefony SM6125 i nie tylko) i „pożyczyć” co się da;
- czujniki są na ADSP (FastRPC + SSC);

Dźwięk – research 11.12 (sprawdzone w źródłach):
- strona iOS JUŻ JEST (z redwooda): wtyczka HAL `userland/src/audio_plugin.c` → `/dev/redwood-audio`
  w jądrze, `sound_test.c`, `tools/sound.py` (nagranie z rec_sound=N). Brakuje: jądro → głośnik;
- sprzęt ginkgo (fabryczny `ginkgo-trinket-audio.dtsi`, w repo Huabin1010/ginkgo-mainline-linux,
  reference/downstream/dts/xiaomi/ginkgo/): kodek cyfrowy bolero (3 makra, WSA wyłączone), kodek
  analogowy WCD937x (słuchawki, mikrofony, MIC BIAS 2,7 V), głośnik przez **wzmacniacz I2S z primary
  MI2S**: warianty MAX98927 (I2C QUP SE1, 0x3a), TAS2562 (QUP SE1, 0x4c; reset GPIO 27, irq 132) albo
  TAS2563 (QUP SE4, 0x4c; reset GPIO 22, irq 117);
- QUP SE1 to TA SAMA magistrala co podświetlenie KTD3137 (GPIO 4/5, bit-bang w redwood_battery.c) →
  tani pierwszy krok: odpytać 0x3a i 0x4c tym samym kodem I2C i ustalić, który wzmacniacz ma willow;
  ZROBIONE (11.12, run 1019): **ten telefon ma MAX98927** (0x3a na QUP0 SE1 odpowiada przy puszczonym
  resecie GPIO 27; 0x4c na SE1 i SE4 milczą). Log: „willow: speaker amplifier: MAX98927”,
  `kern.redwood.willow_amp` = 1. Magistrala I2C w jądrze jest teraz ogólna (`bus_transfer(sda, scl,
  adres, rejestr, …)`), KTD to jej opakowanie;
- od 11.12 iOS ma wyjście „Speaker” (wtyczka HAL, patrz pkt 4): dźwięk trafia do /dev/redwood-audio,
  który na razie tylko go liczy (brak „ujścia” – sterownika, który by grał);
- sygnał I2S daje LPASS; w mainline SM6125 nie ma audio, najbliższe jest SM6115 (seria Kandagatli,
  wiązania rx/tx/va macro, 2025-10). Prawdopodobnie potrzebny ADSP (q6afe/APR) – droga z samego APPS
  (jak lpass-sc7180) niesprawdzona i bywa blokowana przez TrustZone (wątek Radxa, inny SoC). Plan:
  ADSP (jak MSS: PIL + GLINK/QRTR, już umiemy) → AFE port primary MI2S → wzmacniacz po I2C;
Kamera – projekt (11.12, pomysł użytkownika: „sterownik, który mówi: tu nie przejdziesz, idź do naszego”):
- gotowe aplikacje aparatu nie pomogą: wszystkie idą przez AVFoundation → mediaserverd (CMCapture) →
  sterownik ISP Apple (AppleH1xCamIn), którego nie ma;
- kroki, każdy daje coś do sprawdzenia:
  (fakty sprzętowe i przepis na krok 1: `docs/willowcam.md`)
  1. jądro: zasilanie + zegar sensora + I2C kamer (CCI), odczyt ID sensora przedniego/szerokiego
     (OV13B10/OV8856 mają tablice w mainline) – „sensor odpowiada”, ~1 sesja;
  2. jądro: CSIPHY → CSID → VFE (camera v2, jak SDM660) → surowe klatki w pamięci, /dev/willow-camera;
     najtrudniejsze i najbardziej niepewne, 3–6 sesji;
  3. willowcamd: demozaikowanie (najpierw CPU, mała rozdzielczość), prosta auto-ekspozycja i balans
     bieli, klatki w IOSurface dla wszystkich klientów;
  4. aplikacja WillowCam (TrollStore): podgląd + zdjęcie do galerii;
  5. „tu nie przejdziesz”: przekierowanie zamiast podrabiania ISP. Podrabianie AppleH1xCamIn w jądrze =
     emulacja prywatnego ISP Apple, odpada. Realnie: (a) tweak wstrzykiwany do aplikacji, podmieniający
     AVCaptureDevice/DeviceInput/VideoDataOutput/PreviewLayer/PhotoOutput na klatki z willowcamd
     (publiczne API, działa dla większości aplikacji, np. skaner QR, komunikatory), później ewentualnie
     (b) hak w CMCapture w mediaserverd – wtedy także systemowy Aparat; prywatne API iOS 16.5, trudniej;
- czujniki: postmarketOS hexagonrpcd + libssc działa na SDM845/SM8550; dla SM6125/SM6115 brak
  potwierdzenia. Kamera: brak camss dla sm6125 w mainline (bez zmian względem raportu).
- kamera: camera v2, pasuje do sterownika SDM660 z mainline.

## 9. Loader po angielsku z opcją polskiego (pod GitHuba)  ← ZROBIONE (11.12, run 1017)

- `xnuloader/willow_lang.h` (TR("en", "pl")), `willow_lang_store.h` (plik \EFI\BOOT\willow-lang.txt na
  /cache, przez UEFI Simple File System); 8. karta menu „Language: English / Język: polski”; tłumaczone
  menu, ekran startu, ekran ładowania, komunikaty restartu; stopka github.com/PanS4ge + podpis Claude;
  „×” → „x” (czcionka nie ma tego znaku); podgląd: `python tools/render_menu.py out/menu-lang`;
- sprawdzone: loader czyta swoją partycję („language: English” w logdump run1017); zapis przy pierwszej
  zmianie języka (log: „kept in willow-lang.txt”);

- wszystkie teksty `xnuloader` (boot_menu.h, menu_paint.h, charge_screen.h, ui.h) przez tablicę
  tłumaczeń;
- domyślnie angielski; polski wybierany w menu i zapamiętany.

## 10. Pasek ładowania w stylu Visty  ← ZROBIONE (11.12, run 1019)

- zielone, przesuwające się segmenty w ramce (marquee) na czarnym tle;
- bez logo i nazw Microsoftu.
- `menu_paint.h`: ramka 340×30 (dwa pierścienie, czarne wnętrze), trzy szkliste zielone bloki 26 px,
  przejazd co 2,2 s; `boot_menu.h` rysuje go 20 razy/s (wcześniej 8) i czyści z pamięci podręcznej
  tylko jego wiersze; spinner i pasek „postępu” usunięte (i tak nie mówiły, ile zostało). Logi run
  1019–1021: „iOS has the panel after ~26 s”. Podgląd: `out/menu-lang/boot_screen*.png`.

## 11. Cała pamięć telefonu widoczna w iOS (prośba z 11.12)

- do 16.12 Ustawienia → Pamięć pokazywały ~20 GB: /var to ramfs w RAM, który zgłasza 16 GiB
  (rm_shown_pages = 1048576 stron po 16 KB), do tego ~4 GB wolumenu systemowego;
- cel: iOS widzi całą partycję userdata eMMC (minus to, co zajmuje system), a dane w /var leżą na flashu
  zamiast w RAM-ie i nie potrzebują var_store save;
- punkt wyjścia: init ma już `var_disk` (HFS+ /private/var na flashu, userland/src); sprawdzić, czemu
  zostało przy ramfs (wydajność zapisu eMMC przez UFS mailbox? ACL/xattr?), i czy archiwum var_store
  (od 8 GiB userdata) da się przenieść jednorazowo na taki wolumen;
- powiązane z punktem 6 (Sileo: /var/jb też w RAM).

**16.12: ZROBIONE, działa na telefonie.** Woluminy założone, dane przeniesione, kolejne starty z nich korzystają (iOS
odpowiada ok. 33 s po restarcie). „Pamięć iPhone'a” liczy prawdziwą pamięć (44 z 128 GB, sprawdzone programem, sama strona
jeszcze nieobejrzana). Nie sprawdzono pierwszego startu z pustym /var.

- Czemu dane były w RAM-ie: 8.12 gotowe jądro nie miało HFS+ („Operation not supported by device”, run 34),
  a własnego nie umieliśmy zbudować; var_store był obejściem. Dzisiejsze jądro ma HFS+ (hfs-627).
- Dwa woluminy HFS+ w userdata (`ufs_volumes` w `bsd/dev/redwood_ufs.c`): `ufs_willow_jb` 4 GiB od bajtu
  24 GiB (`/private/preboot/jb-rw`) i `ufs_willow_data` od 28 GiB do końca, 79 GiB (`/private/var`).
  Archiwum var_store (dwa sloty od 8 i 16 GiB) zostaje nietknięte jako stara kopia.
- `tools/willow-disk.sh` (telefon w OrangeFox) zakłada puste woluminy; pierwszy start z `var_disk=1`
  wypakowuje do nich ostatnie archiwum i dopiero na końcu zakłada `/private/var/.willow-filled`. Przerwane
  zaczyna się od nowa, nieudane = ten start ma dane w RAM-ie jak dotąd. Bez woluminów też jak dotąd.
- `var_store save` na dysku = sync; prawdziwe archiwum robi `var_store pack`. Jądro robi sync przy wyłączaniu.
- Próba bez telefonu: `tools/willow-qemu-disk.sh` (to samo jądro, init i var_store, dysk w układzie willow).
  Przeszły: brak woluminów, napełnienie, napełnienie przerwane, kolejne starty, odcięcie prądu przy zapisie,
  uszkodzone archiwum; ACL, atrybuty, twarde łącza, zapis przez mmap. `ramfs` spada do 0 MB.
- Pierwsze montowanie trwa dłużej (jądro zakłada drzewo atrybutów, ~4900 małych zapisów) + rozpakowanie 441 MB.

**RAM: 3040 MB zamiast 2496.** Telefon ma 4 GB; UEFI ma wolne 3608 MB, ale jądro bierze jeden ciągły kawałek.
Loader leżał pod 0xA1000000 i ciął 3 GB od 0x80000000 na dwoje. Teraz 0x62000000 (`xnuloader/build.sh`,
`common/devices/willow.conf`; drzewo urządzeń nie rezerwuje nic powyżej 0x61A00000; runy 10–14 działały
z loaderem pod 0x61000000 i jądrem od 0x80000000). W QEMU: działa. Zostaje ~530 MB poniżej 0x7DD00000
(0x60000000) i tam mieszka loader z UEFI; scalenie tego z resztą = zmiany w jądrze, nieopłacalne.

Kolejność na telefonie:
1. `cp out/wifi14/test-disk16.img out/willow-ios-trinket.img`, `bash tools/willow-cycle.sh --loader`
   (Wi-Fi, wyłączanie i 3040 MB; woluminów jeszcze nie ma, więc dane w RAM-ie). W logu: „phys window 80000000
   size be000000”, „the radio's interrupt lines work”.
2. Gdy działa: w iOS `var_store save`, do OrangeFox, `bash tools/willow-disk.sh`, restart. W logu: „iOS's data
   moved onto the flash”, potem `ramfs 0` w linii „memory:”.
3. Odwrót: `out/wifi14/normal-f7b914cd.img` + `out/wifi14/loader.before-poweroff.efi`; dane wracają z archiwum
   (stan z ostatniego `save` przed przenosinami).

## 12. Ustawienia → Willow, governory, logi, dane baterii (prośba z 16.12)

**16.12: działa na telefonie**, strona nazywa się teraz „HackiOS Willow”. Oszczędności prądu nie są zmierzone.

- **Ustawienia iOS, ostatnia pozycja: „Willow”** (`willow-hackios-userland/userland/src/willow_settings.m`, budowane
  przez `tools/mk-willow-ios.sh`; po polsku albo angielsku, według języka iOS): Bateria (prąd, moc, dwa wykresy,
  zużycie z ekranem włączonym i zgaszonym), Procesor, Grafika i pamięć, Logi, Kamery, Następny restart,
  Eksperymentalne. Wybór zapisuje się w `/private/var/mobile/Library/Willow/settings`, po starcie przywraca go
  `willow_boot`; rzeczy eksperymentalne nie są przywracane.
- **Procesor:** `kern.redwood.willow_cpu` 0 automatyczny, 1 zawsze max, 2 automatyczny z limitem baterii,
  3 oszczędny, 4 ostrożny, 5 płynny; `willow_dark_cores` zostawia rdzenie Gold w spokoju przy zgaszonym ekranie;
  `willow_touch_boost`. Tryb niskiego zużycia energii z iOS działa na to wszystko (`willowd` → `willow_lowpower`).
- **Grafika, pamięć, szyny:** `willow_gpu`, `willow_ddr`, `willow_rail` (opis nad `power_thread` w
  `redwood_osm.c`). Dotąd GPU 950 MHz, DDR 1804 MHz i szyny na TURBO stały tak bez przerwy. Boot-arg
  `willow_power=0` wyłącza całość. Gdy RPM raz odmówi, wątek wraca na górę i już nic nie zmienia.
- **Bateria w iOS:** stan, prąd i pojemność z miernika PMIC idą do sterownika baterii iOS
  (boot-arg `willow_power_source=0` wyłącza); historia co 5 minut z 48 godzin w `willow_battery_history`.
- **Logi:** loader przed startem odkłada log poprzedniego przebiegu w `logdump` (31 miejsc po 2 MB, najstarszy
  znika; z kilku startów bez jądra pod rząd zostaje ostatni). `willow_boot` robi z nich pliki
  `Library/Willow/Logs/run-NNNN[-panic].txt`; ile zostaje, ustawia się w Logach (domyślnie 20, a gdy /var jest
  w RAM-ie najwyżej 5). `tools/willow-cycle.sh` nie zeruje już `logdump`, a zachowane przebiegi zapisuje w
  `out/runs/` (`tools/willow-runs.py`).
- **Sprawdzone w QEMU:** log przechodzi przez kolejne starty i trafia do plików, ustawienia wracają po starcie,
  zostawianie rdzeni w spokoju, dane na HFS+ bez błędów, czas zapisu jak przed zmianami. QEMU nie ma GPU, RPM,
  miernika baterii ani samego iOS; strona w Ustawieniach i dane baterii działają od 16.12 na telefonie.

Na telefonie, po punkcie 11.1: czy „Willow” jest na końcu Ustawień; prąd w Baterii przed i po zmianie trybu, z ekranem
włączonym i zgaszonym; w logu linie „willow: power:” i „willow: cpu:”. Gdy ekran miga albo telefon się wiesza:
boot-arg `willow_power=0`.

## 13. SideStore w miejscu App Store (prośba z 16.12)  ← DZIAŁA (16.12)

- SideStore siedzi w obrazie prefiksu (`tools/sidestore.py` → `jb.apfs`, wgrywa go `tools/willow-jb.sh`) na miejscu
  App Store w docku. Biblioteka `userland/src/willow_store.m` dodaje 17 źródeł i zmienia przycisk: jedno tapnięcie
  FREE pobiera, instaluje (przez `willowd install` → TrollStore) i otwiera aplikację. Bez Apple ID, pliku parowania,
  pytania o powiadomienia.
- Własne źródło (`tools/store/willow-apps.py` → `willow-apps.json`): tylko wolne programy z wydań ich autorów.
  Użytkownik nie chce w nim webappek. Piracki i przerabiany katalog (iosboom, appdb, „++”) nie wchodzi.
- Programy rysujące Metalem (Flutter, gry) są pominięte, bo się tu nie otworzą: `METAL = False` w generatorze.
  W cudzych źródłach takie zostają.

## 14. Grafika staje po błędzie jednego programu (16.12)  ← NAPRAWIONE, sprawdzone na telefonie

- Objaw: obraz stoi, `rcon` odpowiada; w logu „no answer”, „THE SMMU REFUSED … syndrome 0x13” (zapis pod adres,
  którego nikt nie ma). Przyczyna zatrzymania: SMMU bez bitu HUPCF (`SMMU_SCTLR_SERVE_AFTER_FAULT`) po jednym
  odrzuconym zapisie nie obsługuje już niczego. Linux ustawia ten bit dla Adreno, redwood też; `redwood_a610.c`
  go nie miał. Teraz ma.
- Skąd sam zły zapis: **nie wiadomo**, drugi raz nie wystąpił. Jądro mówi teraz w logu „a610: gpu: fault” i czyj to
  adres (`redwood_gpu_whose`: za końcem bufora, w oddanym za wcześnie, czy niczyj).
- Gdy rdzeń i tak stanie na 2 s, dostaje nowe zasilanie i start (`a610_gpu_recover`, 23 ms, do 32 razy na przebieg);
  oddane mu zadania przepadają. Próba: `sysctl kern.redwood.willow_gpu_hang=1`. Sprawdzony tak tylko postój
  procesora poleceń, nie każdy rodzaj zawieszenia.

## 15. Metal i OpenGL ES dla programów  ← NIEZACZĘTE, największa przeszkoda dla sklepu

- `MTLCreateSystemDefaultDevice()` daje nil, a OpenGL ES (`eagl.c`) działa tylko w serwerze okien. Dlatego gry
  (DevilutionX: „Couldn't find matching render driver”) i wszystko z Fluttera nie rysuje.
- Upstream ma niepełny sterownik Metala (`redwoodmetal.m`): bez kopiowania (blit), MSAA resolve, stert i zdarzeń.
  Kompilator shaderów dla niego zbudowany 16.12 na Proxmoxie:
  `xnu-deps/build/mesa/out/libredwoodair.dylib` (`AIR=1 tools/mk-mesa.sh`, około 3 min).
- Krok tańszy: `EAGLContext` i `CAEAGLLayer` w programach przez naszą `libredwood-gl` (gry na SDL, Xash3D).

## Czeka na użytkownika

- porządki na Proxmoxie (11.12: użytkownik zdecydował zostawić na razie): /root/willow-build (2,3 GB) i 28
  pakietów z INSTALLED.txt (symulacja apt: nic z Proxmoxa); wszystkie źródła i wyniki budowania są lokalnie;
  VM 104 działa;

- ekran ładowania (wyłączony telefon + ładowarka): bez tekstu, gaśnie po 8 s, klik power gasi i zapala,
  przytrzymanie 1,5 s włącza telefon;
- **kamery: systemowy Aparat pokazuje obraz z OV8856 i zapisuje zdjęcia** (16.12, zwykły obraz z Wi-Fi). Zostało: Live Photo, filmy,
  przednia i główna 48 MP, kolory. Szczegóły: `docs/willowcam.md`;
- ekran ładowania: gasi też podświetlenie (układ KTD3137 po I2C); wgrane, czeka na potwierdzenie użytkownika;
- Ustawienia > HackiOS Willow: sekcja „Vibeowanie” (dawniej „Claude”) jest widoczna tylko w czasie pracy.
