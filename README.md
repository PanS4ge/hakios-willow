# HackiOS on the Redmi Note 8T (willow)

iOS 16.5 on the Xiaomi Redmi Note 8T (`willow`, Snapdragon 665 / SM6125, Adreno 610): Apple's open-source
XNU kernel with this port's drivers, and the unmodified iOS 16.5 user space of the iPhone X on top of it.
It boots from the phone's own flash, with no PC needed.

A port of [HackiOS](https://github.com/oosexgang/hakios-xnu-kernel) by OOSEX GANG, which runs on the
POCO X5 Pro. **Everything for willow is on this branch, `willow`.** The repository's other branches
(`common`, `main`, `mtk`, `opencore`, …) come from that upstream project, which this repository is a
fork of. You do not need them.

> This is a research project, not a daily driver: no SIM, no sound, one camera of five. Installing it
> **replaces Android** on the phone. No files of Apple's iOS are in this repository: you download
> iOS 16.5 yourself, from Apple's servers, with the scripts in `ios165/`.

## What works

| Part | | Notes |
|---|---|---|
| Boot from flash | ✅ | Mu-Silicium UEFI on `boot` → this port's loader on `/cache` → XNU; about 30 s from the menu to iOS |
| Boot menu | ✅ | iOS, iOS sharp (3×), verbose, restart, OrangeFox, fastboot, power off, language (English/Polish); volume keys + power |
| iOS 16.5 | ✅ | home screen, lock screen, Settings, Safari, the built-in apps |
| CPU | ✅ | all 8 cores, the speed by load (OSM): up to Silver 1.8 GHz / Gold 2.0 GHz on a charger, 1.4 GHz on battery, down to 288 MHz with the screen off; the missing LSE atomics are emulated |
| Storage | ✅ | eMMC, through the loader |
| Apps and settings kept | ✅ | `/var` and Sileo's `/var/jb` are HFS+ volumes on the flash (`tools/willow-disk.sh`); without them `/var` is in RAM and saved every 10 minutes |
| Display | ✅ | 1080×2340, NT36672A, scale 2 by default |
| Brightness, screen off | ✅ | KTD3137 backlight; the Control Center slider works |
| Touchscreen, buttons | ✅ | Novatek NT36xxx; power, volume |
| GPU | ✅ | Adreno 610 at 950 MHz; the UI is drawn with OpenGL ES (Mesa freedreno) |
| Battery level, charging | ✅ | from the PMIC; the boot menu shows the charge and the real current, the loader has a charging screen |
| Clock | ✅ | the PMIC's RTC |
| Vibration | ✅ | PMI632 vibrator, driven by iOS's haptics |
| USB console | ✅ | CDC-NCM to a PC: `tools/willow.py` |
| Sileo, TrollStore | ✅ | rootless Procursus under `/var/jb` |
| Wi-Fi | ✅ | WCN3990: networks and password in iOS's Settings, joins by itself after a restart. WPA2-PSK with AES only: no WPA3-only, no open networks ([below](#wi-fi)) |
| Settings > HackiOS Willow | ✅ | performance profiles, battery details and history, logs of earlier starts, the USB switch |
| Back camera, 8 Mpix (OV8856) | ⚠️ | live picture and photos in iOS's own Camera app: 1632×1224 at 30 frames a second, a photo is that frame enlarged to 4032×3024 and saved as JPEG; HEIC is slow (6 s), Live Photo does not work ([docs/willowcam.md](docs/willowcam.md)) |
| Bluetooth | ❌ | |
| SIM, calls, mobile data | ❌ | the modem runs, nothing on our side talks to it |
| Apps that need Metal or OpenGL ES | ❌ | games and everything made with Flutter stay blank or stop |
| Sound | ❌ | iOS has its audio output; the speaker amplifier (MAX98927) answers; nothing plays yet |
| The other cameras | ❌ | the 48 Mpix S5KGM1 and the 13 Mpix OV13855 are found, there is no driver for them; the front camera stays black |
| Sensors, NFC, fingerprint | ❌ | |

What is being worked on, and in what order: [docs/PLAN-willow-reszta.md](docs/PLAN-willow-reszta.md) (in Polish).

## Installing

This takes an afternoon and some care. It was done on Windows; the commands below are for **Git Bash**
(the terminal of Git for Windows).

### What you need

- A Redmi Note 8T (willow) with its **bootloader unlocked** (Xiaomi's Mi Unlock tool). Tested on a 4 GB model.
- **OrangeFox recovery** for willow, flashed to `recovery` (`fastboot flash recovery OrangeFox.img`).
- A Windows PC with [Git for Windows](https://git-scm.com/download/win), [Python 3](https://www.python.org/),
  [LLVM](https://github.com/llvm/llvm-project/releases) (clang and lld, in `C:\Program Files\LLVM`),
  [7-Zip](https://www.7-zip.org/) 23 or newer and Android's
  [platform-tools](https://developer.android.com/tools/releases/platform-tools) (`adb`, `fastboot`) on the `PATH`.
- About 15 GB of free disk space: iOS 16.5 is downloaded from Apple (about 7 GB) and unpacked.

### What it overwrites

`boot`, `system`, the files in `/cache/EFI`, and `userdata` from 8 GiB on (iOS's data).
Android and its data are gone afterwards. To go back, flash a MIUI fastboot ROM with Xiaomi's flash tool.

### Read this before you start

**Nobody has followed this guide from beginning to end on another phone yet.** All of it was done step by step on one
Redmi Note 8T with 4 GB of RAM and 128 GB of storage. These are the places where you may get stuck:

1. **Your `userdata` partition has to be the same as on that phone.** The loader, the kernel and `tools/willow-disk.sh`
   all have its place and size written into them, so that they never write anywhere else. On a 64 GB phone, or with
   another partition table, they refuse, and iOS cannot keep anything on the flash. Check it in OrangeFox before
   you erase anything:

   ```bash
   adb shell 'cd /sys/class/block/$(basename $(readlink -f /dev/block/by-name/userdata)) && cat start size'
   ```

   It has to print `19496960` and `224788447`. The loader compares the partition's GUIDs too (`willow_var_store` in
   `xnuloader/loader.c`); whether they are the same on every phone is not known. With other values you have to change
   them in the loader, in the kernel (`ufs_stores` in `xnu/files/bsd/dev/redwood_ufs.c`) and in `willow-disk.sh`, and
   build both again.
2. **Unpacking iOS on Windows needs a tool that is not in this repository yet**: `tools/unzbm`, for the files Apple
   compressed with LZBITMAP. `ios165/unpack-windows.py` (step 3) stops without it. On Linux `ios165/fetch.sh` does all
   of step 3 and builds its own decompressor from the source in `xnu-deps/build/lzbitmap`.
3. **The steps below give a slow interface, drawn by the processor.** To have the GPU draw it you also need the
   OpenGL ES library in `gl-willow/`. It is not in this repository and has to be built on Linux:
   `tools/mk-mesa.sh`, then `tools/mk-willow-gl.sh` (see [Building](#building)).
4. **The first start on empty volumes has not been tried** (see [step 7](#7-first-start)).

### 1. Back up the phone's own partitions

Boot into OrangeFox, connect the cable, and keep these files somewhere safe and private. `persist`,
`modemst1`, `modemst2`, `fsg` and `fsc` hold the phone's IMEI, MAC addresses and calibration:

```bash
mkdir -p backup
for p in persist modemst1 modemst2 fsg fsc boot; do adb pull /dev/block/by-name/$p backup/$p.img; done
```

### 2. Get the code

```bash
git clone -b willow https://github.com/PanS4ge/hakios-willow.git
cd hakios-willow
export MSYS_NO_PATHCONV=1          # keeps Git Bash from rewriting the phone's /paths in adb commands
```

### 3. Get iOS 16.5 (20F66, iPhone X)

It has to be exactly this version: the port's libraries hook fixed addresses in it.

```bash
cd ios165
python fetch-from-ipsw.py 096-04088-077.dmg rootfs.dmg        # the root filesystem, 4.7 GB
python fetch-from-ipsw.py 096-04666-078.dmg cryptex-os.dmg    # the OS cryptex, 2.7 GB
python fetch-from-ipsw.py 096-03536-083.dmg cryptex-app.dmg   # the App cryptex (Safari and others)
python unpack-windows.py
cd ..
```

`fetch-from-ipsw.py` reads only these three disk images out of Apple's IPSW and resumes broken downloads.
`unpack-windows.py` needs 7-Zip and `tools/unzbm`, a decompressor for Apple's LZBITMAP that is **not in this
repository yet** ([what to do instead](#read-this-before-you-start)).

### 4. Take the phone's firmware

Two pieces of the phone's own firmware are needed. They are not in this repository. (The Wi-Fi's the kernel reads
from the phone's `modem` partition by itself.) In OrangeFox:

```bash
adb shell mount /vendor
mkdir -p fw-a610 fw-touch
for f in a610_zap.mdt a610_zap.b00 a610_zap.b01 a610_zap.b02 a630_sqe.fw; do adb pull /vendor/firmware/$f fw-a610/; done
adb pull /vendor/firmware/novatek_ts_ebbg_fw.bin fw-touch/novatek_ts_fw.bin
```

The touch firmware depends on the panel your phone has. `novatek_ts_ebbg_fw.bin` is right for the
Shenchao/EBBG panel. Other phones may need `novatek_ts_tianma_fw.bin`: compare
`adb shell cat /proc/nvt_fw_version` under Android with the files' versions. Without `fw-a610`, or without
`gl-willow` (see [above](#read-this-before-you-start)), the UI is drawn by the CPU (slower). Without the touch
firmware there is no touch.

For the camera, the sensor's register table is made from Linux's driver (GPL-2.0, so it is not in here). Without
it the Camera app has no picture:

```bash
mkdir -p fw-camera
curl -LO https://raw.githubusercontent.com/torvalds/linux/master/drivers/media/i2c/ov8856.c
python tools/willow-camtable.py ov8856.c fw-camera/camera-ov8856.tab
```

### 5. Build

```bash
bash userland/build_static.sh init var_store rcon willow_scale willow_boot   # the port's own programs (LLVM)
python build_flash_system.py                                        # userland/system.apfs: iOS for `system`
python build_root_apfs.py                                           # userland/root.apfs: the port's files
cp prebuilt/loader.efi xnuloader/loader.efi                         # or build it: bash xnuloader/build.sh
bash tools/willow-image.sh mss_step=14                              # out/willow-ios-trinket.img for `boot`
```

The kernel comes ready-made in `prebuilt/` (`prebuilt/SHA256SUMS`). To build it yourself, see
[Building](#building). `mss_step=14` starts the modem for the Wi-Fi: leave it out for an image without Wi-Fi.

### 6. Flash

The phone in OrangeFox, on the cable:

```bash
python -u tools/flash_system_chunks.py                              # `system`, about 3 minutes
bash tools/willow-disk.sh                                           # two empty volumes for iOS's data in `userdata`
adb shell "mount /cache; mkdir -p /cache/EFI/BOOT"
adb push xnuloader/loader.efi /cache/EFI/BOOT/BOOTAA64.EFI
adb push out/willow-ios-trinket.img /tmp/boot.img
adb shell "dd if=/tmp/boot.img of=/dev/block/by-name/boot bs=4M; sync"
adb reboot
```

### 7. First start

The menu appears: Volume +/− choose, Power confirms, and after 6 seconds it starts iOS by itself.
The first start is slow (about 13 minutes): iOS indexes its apps. After that it takes about 30 seconds.
Shut the phone down from iOS (hold Power, slide), so that everything is written out.

The volumes of `willow-disk.sh` are new: on the phone this was made on they were filled from an older installation's
saved `/var`. **A first start on empty ones has not been tried.** If it does not come up, start without them:
take `var_disk=1` out of `tools/willow-cmdline.txt` and make and flash the image again (`/var` is then in RAM, as before).

### Updating

Once iOS runs and the cable is in, `tools/willow-cycle.sh` does a whole round: it
restarts into OrangeFox, keeps the last boot's log in `out/`, flashes `out/willow-ios-trinket.img`
(`--loader`: the loader too), and starts iOS again:

```bash
bash tools/willow-cycle.sh --loader
```

`tools/willow.py` is the USB console: `run CMD`, `push`, `pull`, `dmesg`, `screenshot`.

## Wi-Fi

`bsd/dev/redwood_mss.c` starts the modem and serves it (QRTR, the service locator, RMTFS, TFTP, the service
registry); the modem loads the Wi-Fi firmware (`wlanmdsp.mbn`) and starts it. `bsd/dev/willow_wlan.c` then
has the conversation Android has with it (WLFW: its memory, the board file, calibration) until the firmware
says ready, and Linux's ath10k takes over, on the layer upstream made for ath11k (`wifi/lx`,
`tools/mk-ath10k.sh`). `willowd` joins the known network after a start, because iOS's wifid does not do it here.
Boot argument: `mss_step=14`. Details: [docs/PLAN-willow-reszta.md](docs/PLAN-willow-reszta.md), point 7.

## Building

- **Kernel**: on Linux (a Debian VM was used), with upstream's toolchain (theos and the iPhoneOS 16.5
  SDK; see [docs/hackios-upstream-README.md](docs/hackios-upstream-README.md)):
  `tools/mk-ath10k.sh` (the Wi-Fi driver), then `./xnu-build.sh -j8 -k`, then copy `mach.development.bcm2837` from `xnu-src/.../BUILD/obj/`
  to `prebuilt/`. The port's kernel files are in `xnu/files/`.
- **Loader**: on Windows, with LLVM: `PATH="/c/Program Files/LLVM/bin:$PATH" bash xnuloader/build.sh`.
  `python tools/render_menu.py out/menu` draws the menu to PNG files without a phone.
- **OpenGL ES** (optional, but without it the processor draws the UI, which is slow): Mesa with `tools/mk-mesa.sh` and
  the bridge from `userland/src/eagl.c` with `tools/mk-willow-gl.sh`, both on Linux, into `gl-willow/`.
- **The audio plug-in** (optional, it carries iOS's haptics to the vibrator): `userland/src/audio_plugin.c`,
  built as a bundle with the iOS SDK, into `audio-willow/RedwoodAudio`.
- **willow's programs for iOS** (the Settings page, `willowd`, the store's helper; ready-made in `prebuilt/userland`):
  `WILLOW_BUILD_HOST=root@HOST bash tools/mk-willow-ios.sh`, on a Linux machine with theos.
- **Sileo** (optional): `tools/mk-jb.sh`, then `tools/willow-jb.sh` in OrangeFox.

The kernel's command line is in `tools/willow-cmdline.txt`. It may be at most 607 characters, the
loader's own included, and `tools/willow-image.sh` checks that.

## Hardware

| | |
|---|---|
| SoC | SM6125: 4× Kryo 260 Gold + 4× Silver, no LSE atomics |
| RAM | 4 GB (3 GB models are untested) |
| Storage | eMMC |
| Panel | Novatek NT36672A, video mode, 1080×2340 (Shenchao or Tianma, by phone) |
| GPU | Adreno 610 |
| PMICs | PM6125, PMI632 (charger, fuel gauge, vibrator) |
| Speaker amplifier | MAX98927 (on this phone; others may have a TAS2562/TAS2563) |
| Wi-Fi / Bluetooth | WCN3990, Wi-Fi firmware on the modem |

## Safety

Keep the backups from step 1 private: they contain the phone's IMEI. This repository has no files of
iOS and none of the phone's firmware. `prebuilt/uefi` holds the Mu-Silicium UEFI build and the phone's
stock device tree.

## Credits and license

- [HackiOS](https://github.com/oosexgang/hakios-xnu-kernel) by OOSEX GANG: the kernel work, the loader,
  the userland. The kernel side is under the Apple Public Source License 2.0 ([LICENSE](LICENSE)), the
  userland side under MIT ([LICENSE-userland](LICENSE-userland)). Third-party code keeps its own
  license: [prebuilt/NOTICES.md](prebuilt/NOTICES.md).
- The willow port: first commits by Floppik; continued by [PanS4ge](https://github.com/PanS4ge), with
  code written together with Claude (Anthropic).
- Also used: [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) (UEFI), OrangeFox, Mesa,
  Procursus, Sileo, TrollStore.

HackiOS is an independent research project and is not affiliated with, authorised or endorsed by Apple
Inc. iOS, iPhone and Apple are trademarks of Apple Inc.

## Po polsku

iOS 16.5 na Redmi Note 8T: startuje z pamięci telefonu, bez komputera. Działają: ekran, dotyk, przyciski,
GPU, jasność, bateria, wibracje, Wi-Fi, Safari, Sileo i TrollStore. Tylny aparat 8 Mpix daje podgląd i zapisuje zdjęcia
w systemowym Aparacie (bez Live Photo). Nie działają: SIM, dźwięk, Bluetooth, pozostałe aparaty i gry. Instalacja **usuwa Androida**. Instrukcja jest wyżej, w części
[Installing](#installing).

**Zanim zaczniesz:** nikt jeszcze nie przeszedł tej instrukcji od początku do końca na innym telefonie. Cztery miejsca,
w których można utknąć:
- partycja `userdata` musi być taka sama jak na telefonie, na którym to powstało (4 GB RAM, 128 GB pamięci). Na wersji
  64 GB zapis danych się nie uda bez przebudowania loadera i jądra. Sprawdź to przed kasowaniem, komenda jest w
  [Read this before you start](#read-this-before-you-start);
- do rozpakowania iOS na Windowsie brakuje w repozytorium narzędzia `tools/unzbm`. Na Linuksie robi to `ios165/fetch.sh`;
- same główne kroki dają wolny interfejs rysowany procesorem. Bibliotekę dla GPU trzeba zbudować osobno na Linuksie;
- pierwszy start na pustych partycjach nie był sprawdzony.

Wszystko jest w gałęzi `willow`; pozostałe gałęzie pochodzą z projektu
HackiOS, z którego to repozytorium jest forkiem.
