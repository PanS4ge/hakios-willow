#!/bin/bash
# willow-cam-test.sh [look|block|SOCKET...]: WillowCam's first step, one register at a time (docs/willowcam.md, step 1).
#
#   look (the default)  only reads: every pin of the cameras alone, the sensors' clocks, then all of it at once
#   block               the SoC's own camera block: power, clocks, its parts' versions (no pin, no sensor)
#   0 to 4              then switch that socket on and ask which image sensor is there (3 first: the simplest)
#
# Both uses of kern.redwood.willow_cam_probe on 2026-12-16 took the phone down and left no log. So every step is
# written down HERE, on the computer, before it is asked for: the last line of out/cam-test.txt is the one that did
# it. Wants a kernel with willow_try_read32() and no mss_step; stops at the first step the phone does not survive.
set -u
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
W=${WILLOW_CONSOLE:-python tools/willow.py}
OUT=${WILLOW_CAM_OUT:-out/cam-test.txt}
say() { echo "$(date +%T) $*" | tee -a $OUT; }

step() {                                        # VALUE WHAT
	say "next: $2 (willow_cam_probe=$1)"
	timeout 40 $W run sysctl kern.redwood.willow_cam_probe=$1 >>$OUT 2>&1
	sleep 1
	if ! timeout 10 $W ping >/dev/null 2>&1; then
		sleep 3
		if ! timeout 10 $W ping >/dev/null 2>&1; then
			say "THE PHONE IS GONE after: $2"
			exit 1
		fi
	fi
	timeout 30 $W dmesg >out/cam-dmesg.txt 2>/dev/null
	[ "$(grep -ac "willow: cam:" out/cam-dmesg.txt)" -ge "$SEEN" ] || SEEN=0        # (the log has come round)
	grep -a "willow: cam:" out/cam-dmesg.txt | tail -n +$(( SEEN + 1 )) | tee -a $OUT
	SEEN=$(grep -ac "willow: cam:" out/cam-dmesg.txt)
}

timeout 10 $W ping || exit 1
SEEN=0
timeout 30 $W dmesg >out/cam-dmesg.txt 2>/dev/null
SEEN=$(grep -ac "willow: cam:" out/cam-dmesg.txt)
say "---- $* ----"
[ $# -gt 0 ] || set -- look
for what in "$@"; do
	case $what in
	look)
		for clock in 0 1 2 3; do step $(( 300 + clock )) "read MCLK$clock"; done
		for pin in 34 35 36 37 44 45 46 47 48 49 86 119 131 100 101 38 39 40 41 42 123; do
			step $(( 100 + pin )) "read GPIO $pin"
		done
		step 2 "read all of them" ;;
	block) step 3 "the SoC's camera block: power, clocks, versions" ;;
	[0-4]) step $(( 10 + what )) "socket $what: which sensor" ;;
	*) echo "usage: $0 [look] [block] [0-4 ...]"; exit 2 ;;
	esac
done
say "done"
