#!/bin/bash
# willow-image.sh [EXTRA BOOT-ARGS...]: out/willow-ios-trinket.img from prebuilt/mach.development.bcm2837,
# xnuloader/loader.efi, the userland's root.apfs and flashboot.apfs, and the command line in
# tools/willow-cmdline.txt (+ rtc_offset= from tools/willow-rtc-offset.txt, + the arguments).
set -eu -o pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
if [ -n "${WILLOW_USERLAND:-}" ]; then
	U=$WILLOW_USERLAND
elif [ -d userland/src ]; then
	U=userland                                      # one checkout of github.com/PanS4ge/hakios-willow
else
	U=../willow-hackios-userland/userland           # the two halves side by side
fi
CMD="$(cat tools/willow-cmdline.txt)"
if [ -s tools/willow-rtc-offset.txt ]; then
	CMD="$CMD rtc_offset=$(cat tools/willow-rtc-offset.txt)"
fi
if [ $# -gt 0 ]; then
	CMD="$CMD $*"
fi
# The loader puts ~118 characters of its own before these (debug=0x8 bootcpu=1 core=1 rd=md0
# device=willow ufs_shared_pa=... battery_shared_pa=...) and the kernel's line holds 607 (BOOT_LINE_LENGTH
# 608 in xnuloader/loader.c and pexpert's boot.h): what goes past is cut off without a word. Runs 90-93
# (11.12) lost backlight_level, rtc_offset and every argument given here that way.
LOADER_OWN=118
if [ $(( ${#CMD} + LOADER_OWN )) -gt 607 ]; then
	echo "willow-image.sh: the kernel's command line would be $(( ${#CMD} + LOADER_OWN )) characters of 607: shorten tools/willow-cmdline.txt" >&2
	exit 1
fi
echo "command line: $(( ${#CMD} + LOADER_OWN )) characters of 607"
python xnuloader/mkpayload.py -o out/willow-ios-payload.bin loader.efi=xnuloader/loader.efi \
	kernel=prebuilt/mach.development.bcm2837 ramdisk=$U/root.apfs resident=$U/flashboot.apfs --cmdline "$CMD" | tail -1
python build_willow_ios_trinket.py | tail -1
echo "image $(sha256sum out/willow-ios-trinket.img | cut -c1-16)"
