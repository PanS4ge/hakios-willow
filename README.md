# HackiOS on the Redmi Note 8T (willow)

iOS 16.5 on the Xiaomi Redmi Note 8T (`willow`, Snapdragon 665 / SM6125, Adreno 610): Apple's open-source
XNU kernel with this port's drivers, and the unmodified iOS 16.5 user space of the iPhone X on top of it.
It boots from the phone's own flash, with no PC needed.

A port of [HackiOS](https://github.com/oosexgang/hakios-xnu-kernel) by OOSEX GANG, which runs on the
POCO X5 Pro. **Everything for willow is on this branch, `willow`.** The repository's other branches
(`common`, `main`, `mtk`, `opencore`, …) come from that upstream project, which this repository is a
fork of. You do not need them.

> This is a research project, not a daily driver: no Wi-Fi, no SIM, no sound, no camera. Installing it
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
| Apps and settings kept | ✅ | `/var` lives in RAM, is restored from flash at boot and saved every 10 minutes and at power-off |
| Display | ✅ | 1080×2340, NT36672A, scale 2 by default |
| Brightness, screen off | ✅ | KTD3137 backlight; the Control Center slider works |
| Touchscreen, buttons | ✅ | Novatek NT36xxx; power, volume |
| GPU | ✅ | Adreno 610 at 950 MHz; the UI is drawn with OpenGL ES (Mesa freedreno) |
| Battery level, charging | ✅ | from the PMIC; the boot menu shows the charge and the real current, the loader has a charging screen |
| Clock | ✅ | the PMIC's RTC |
| Vibration | ✅ | PMI632 vibrator, driven by iOS's haptics |
| USB networking | ✅ | CDC-NCM to a PC: a console (`tools/willow.py`) and internet through Windows' Internet Connection Sharing |
| Sileo, TrollStore | ✅ | rootless Procursus under `/var/jb` |
| Wi-Fi | ❌ | the modem and its Wi-Fi firmware run and say "ready"; the driver that scans and connects is not there yet ([below](#wi-fi-where-it-stands)) |
| Bluetooth | ❌ | |
| SIM, calls, mobile data | ❌ | the modem runs, nothing on our side talks to it |
| Sound | ❌ | iOS has its audio output; the speaker amplifier (MAX98927) answers; nothing plays yet |
| Cameras | ❌ | being written: [docs/willowcam.md](docs/willowcam.md) |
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

`boot`, `system`, the files in `/cache/EFI`, and part of `userdata` (the saved `/var`, 8 GiB into it).
Android and its data are gone afterwards. To go back, flash a MIUI fastboot ROM with Xiaomi's flash tool.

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
`unpack-windows.py` explains in its header what it needs (7-Zip, and a decompressor for Apple's LZBITMAP).

### 4. Take the phone's firmware

Two pieces of the phone's own firmware are needed. They are not in this repository. In OrangeFox:

```bash
adb shell mount /vendor
mkdir -p fw-a610 fw-touch
for f in a610_zap.mdt a610_zap.b00 a610_zap.b01 a610_zap.b02 a630_sqe.fw; do adb pull /vendor/firmware/$f fw-a610/; done
adb pull /vendor/firmware/novatek_ts_ebbg_fw.bin fw-touch/novatek_ts_fw.bin
```

The touch firmware depends on the panel your phone has. `novatek_ts_ebbg_fw.bin` is right for the
Shenchao/EBBG panel. Other phones may need `novatek_ts_tianma_fw.bin`: compare
`adb shell cat /proc/nvt_fw_version` under Android with the files' versions. Without `fw-a610`
the UI is drawn by the CPU (slower). Without the touch firmware there is no touch.

### 5. Build

```bash
bash userland/build_static.sh init var_store rcon willow_scale     # the port's own programs (LLVM)
python build_flash_system.py                                        # userland/system.apfs: iOS for `system`
python build_root_apfs.py                                           # userland/root.apfs: the port's files
cp prebuilt/loader.efi xnuloader/loader.efi                         # or build it: bash xnuloader/build.sh
bash tools/willow-image.sh                                          # out/willow-ios-trinket.img for `boot`
```

The kernel comes ready-made in `prebuilt/` (`prebuilt/SHA256SUMS`). To build it yourself, see
[Building](#building).

### 6. Flash

The phone in OrangeFox, on the cable:

```bash
python -u tools/flash_system_chunks.py                              # `system`, about 3 minutes
adb shell "mount /cache; mkdir -p /cache/EFI/BOOT"
adb push xnuloader/loader.efi /cache/EFI/BOOT/BOOTAA64.EFI
adb push out/willow-ios-trinket.img /tmp/boot.img
adb shell "dd if=/tmp/boot.img of=/dev/block/by-name/boot bs=4M; sync"
adb reboot
```

### 7. First start

The menu appears: Volume +/− choose, Power confirms, and after 6 seconds it starts iOS by itself.
The first start is slow (about 13 minutes): iOS indexes its apps. After that it takes about 30 seconds.
Shut the phone down from iOS (hold Power, slide) so that `/var` is saved; it is also saved every 10 minutes.

### Updating

Once iOS runs and the cable is in, save `/var` first; then `tools/willow-cycle.sh` does a whole round: it
restarts into OrangeFox, keeps the last boot's log in `out/`, flashes `out/willow-ios-trinket.img`
(`--loader`: the loader too), and starts iOS again:

```bash
python tools/willow.py run /redwood/bin/var_store save
bash tools/willow-cycle.sh --loader
```

`tools/willow.py` is the USB console: `run CMD`, `push`, `pull`, `dmesg`, `screenshot`.

## Wi-Fi: where it stands

`bsd/dev/redwood_mss.c` starts the modem and serves it (QRTR, the service locator, RMTFS, TFTP, the service
registry); the modem loads the Wi-Fi firmware (`wlanmdsp.mbn`) and starts it. `bsd/dev/willow_wlan.c` then
has the conversation Android has with it (WLFW: its memory, the board file, calibration) until the firmware
says **ready**. Boot argument: `mss_step=12`, off by default, because nothing uses the radio yet and the
modem costs battery.

Until 2026-12-16 the firmware stopped 1 ms after its start (`platform_main.c:platform_main_task:230`). The
cause was ours: the two shared-memory items of SMP2P were swapped, so the firmware could not make its entry
"wlan" there. Next: the driver itself, Linux's ath10k on the layer upstream made for ath11k (`wifi/lx`).
Details: [docs/PLAN-willow-reszta.md](docs/PLAN-willow-reszta.md), point 7.

## Building

- **Kernel**: on Linux (a Debian VM was used), with upstream's toolchain (theos and the iPhoneOS 16.5
  SDK; see [docs/hackios-upstream-README.md](docs/hackios-upstream-README.md)):
  `WIFI_ATH11K=0 ./xnu-build.sh -j8 -k`, then copy `mach.development.bcm2837` from `xnu-src/.../BUILD/obj/`
  to `prebuilt/`. The port's kernel files are in `xnu/files/`.
- **Loader**: on Windows, with LLVM: `PATH="/c/Program Files/LLVM/bin:$PATH" bash xnuloader/build.sh`.
  `python tools/render_menu.py out/menu` draws the menu to PNG files without a phone.
- **OpenGL ES** (optional, for the GPU-drawn UI): Mesa with `tools/mk-mesa.sh` and the bridge from
  `userland/src/eagl.c`, both on Linux, into `gl-willow/`.
- **The audio plug-in** (optional, it carries iOS's haptics to the vibrator): `userland/src/audio_plugin.c`,
  built as a bundle with the iOS SDK, into `audio-willow/RedwoodAudio`.
- **Sileo** (optional): `tools/mk-jb.sh`.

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
GPU, jasność, bateria, wibracje, Safari, Sileo i TrollStore, internet przez kabel USB. Nie działają:
Wi-Fi, SIM, dźwięk, aparat. Instalacja **usuwa Androida**. Instrukcja jest wyżej, w części
[Installing](#installing). Wszystko jest w gałęzi `willow`; pozostałe gałęzie pochodzą z projektu
HackiOS, z którego to repozytorium jest forkiem.
