#!/bin/bash
# willow-cycle.sh [--loader] [--no-boot]: one whole round on the phone, nobody holding buttons.
#
#   1. iOS runs (rcon answers over the cable): "reboot recovery" -- the kernel comes back to the loader
#      with halt=3, the loader sets the PMIC's reboot reason, ABL starts OrangeFox. (Or the phone is in
#      recovery already.)
#   2. In OrangeFox: the last run's log out of logdump to out/runNN.txt, and those of the runs before it that the
#      loader keeps there and this computer has not seen to out/runs/; out/willow-ios-trinket.img to boot
#      (--loader: xnuloader/loader.efi to /cache/EFI/BOOT/BOOTAA64.EFI too), both read back.
#   3. adb reboot, and wait (3 minutes at most) for rcon to answer again. --no-boot stops after 2.
#
# Needs the phone on the cable, and a kernel and loader that know halt=3 (from run 52 on).
set -u
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
SERIAL=${WILLOW_SERIAL:-}                       # empty: the one phone on the cable
A="adb ${SERIAL:+-s $SERIAL}"
W="python tools/willow.py"
LOADER=0
BOOT=1
for arg in "$@"; do
	case $arg in
	--loader) LOADER=1 ;;
	--no-boot) BOOT=0 ;;
	*) echo "usage: $0 [--loader] [--no-boot]"; exit 2 ;;
	esac
done

state() { adb devices | awk -v s="$SERIAL" 'NR > 1 && NF >= 2 && (s == "" || $1 == s) { print $2; exit }'; }

wait_recovery() {
	for i in $(seq 1 60); do
		if [ "$(state)" = recovery ]; then
			# (OrangeFox's adbd comes up once, then once more: a push right after the first one is lost)
			sleep 3
			for j in $(seq 1 20); do
				[ "$(state)" = recovery ] && $A shell true 2>/dev/null && { echo "recovery after $SECONDS s"; return 0; }
				sleep 2
			done
		fi
		sleep 3
	done
	echo "no recovery in 3 minutes (adb: $(state))"
	return 1
}

# 1.
if [ "$(state)" != recovery ]; then
	if $W ping >/dev/null 2>&1; then
		echo "iOS answers: restarting into recovery"
		timeout 8 $W note "Wgrywam nowy system. Telefon zaraz zrestartuje się dwa razy, niczego nie dotykaj." >/dev/null 2>&1 && sleep 3
		$W run reboot recovery
	else
		echo "neither iOS (rcon) nor recovery answers: put the phone into OrangeFox (power + volume up)"
		exit 1
	fi
	wait_recovery || exit 1
fi

# 2.
IMG=out/willow-ios-trinket.img
S=$(stat -c %s $IMG)
WANT=$(sha256sum $IMG | cut -c1-16)
n=$(ls out/run[0-9]*.txt 2>/dev/null | sed 's/[^0-9]//g' | sort -n | tail -1)
LOG=out/run$(( ${n:-0} + 1 )).txt
$A exec-out "dd if=/dev/block/by-name/logdump bs=1M count=64 2>/dev/null" > out/logdump.bin &&
	python tools/willow-runs.py out/logdump.bin --last $LOG --kept out/runs
# the PMIC's clock against the PC's: the difference is what the loader adds to it (rtc_offset=, tools/willow-image.sh)
RTC=$($A shell cat /sys/class/rtc/rtc0/since_epoch 2>/dev/null | tr -d '\r')
if [ -n "$RTC" ] && [ "$RTC" -gt 0 ] 2>/dev/null; then
	echo $(( $(date +%s) - RTC )) > tools/willow-rtc-offset.txt
	echo "rtc: the PMIC's clock $RTC s, offset $(cat tools/willow-rtc-offset.txt) s"
fi
$A push $IMG /tmp/boot.img >/dev/null || exit 1
CMD="dd if=/tmp/boot.img of=/dev/block/by-name/boot bs=4M 2>/dev/null; sync; echo boot \$(head -c $S /dev/block/by-name/boot | sha256sum | cut -c1-16)"
if [ $LOADER = 1 ]; then
	$A push xnuloader/loader.efi /tmp/loader.efi >/dev/null || exit 1
	CMD="$CMD; mount /cache 2>/dev/null; cp /tmp/loader.efi /cache/EFI/BOOT/BOOTAA64.EFI; sync; echo loader \$(sha256sum /cache/EFI/BOOT/BOOTAA64.EFI | cut -c1-16)"
fi
# (logdump stays as it is: the loader keeps what it finds at its beginning before it writes there, log_keep_last)
CMD="$CMD; echo battery \$(cat /sys/class/power_supply/battery/capacity)%"
OUT=$($A shell "$CMD")
echo "$OUT"
echo "$OUT" | grep -q "^boot $WANT" || { echo "boot does not read back as $WANT: not restarting"; exit 1; }
if [ $LOADER = 1 ]; then
	LWANT=$(sha256sum xnuloader/loader.efi | cut -c1-16)
	echo "$OUT" | grep -q "^loader $LWANT" || { echo "the loader does not read back as $LWANT: not restarting"; exit 1; }
fi
[ $BOOT = 1 ] || exit 0

# 3.
$A reboot
rm -f "${TEMP:-/tmp}/willow-local-address.txt"
began=$SECONDS
for i in $(seq 1 45); do
	sleep 4
	if $W ping 2>/dev/null | grep -q answers; then
		echo "iOS answers $((SECONDS - began)) s after the restart"
		# (the banner of step 1 outlives the restart: taken back, once SpringBoard is there to do it)
		sleep 15
		timeout 8 $W note >/dev/null 2>&1
		exit 0
	fi
done
echo "no answer from iOS in 3 minutes ($(state))"
exit 1
