#!/bin/bash
# One visit to OrangeFox, everything the plan (docs/PLAN-gold-gpu-aparat.md, section 0) needs from the
# phone's own Android: run from Git Bash with the phone in OrangeFox and on the cable.
#
#   GPU      /vendor/firmware/a610_zap.* and a630_sqe.fw          -> ../willow-hackios-userland/fw-a610/
#   camera   /vendor/lib64/camera/com.qti.{sensormodule,tuned}.*  -> ../willow-hackios-userland/fw-camera/
#   DT       /sys/firmware/fdt                                   -> out/collect/willow.dtb
#   Gold     cpufreq of every core, and both clusters' OSM words read by devmem, under Linux
#   battery  every power supply's uevent
#   kernel   dmesg (icnss/wlfw for Wi-Fi, qg for the battery)
#
# Reads only: nothing on the phone is written but /tmp, and /vendor is mounted read-only when it is not.
set -u
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
A="adb -s ${SERIAL:-1644bc77}"
OUT=out/collect
UL=../willow-hackios-userland
mkdir -p $OUT $UL/fw-a610 $UL/fw-camera

$A shell 'mountpoint -q /vendor || mount -o ro /dev/block/mapper/vendor /vendor 2>/dev/null || mount -o ro /dev/block/by-name/vendor /vendor 2>/dev/null; ls /vendor/firmware >/dev/null 2>&1 && echo "vendor: mounted" || echo "vendor: NOT mounted"'

echo "== GPU firmware"
for f in $($A shell 'ls /vendor/firmware/ 2>/dev/null | grep -E "^(a610_zap|a630_sqe|a6[0-9]*_gmu|a610)"' | tr -d '\r'); do
	$A pull /vendor/firmware/$f $UL/fw-a610/$f >/dev/null && echo "  $f"
done

echo "== camera modules"
for f in $($A shell 'ls /vendor/lib64/camera/ 2>/dev/null | grep -E "^com\.qti\.(sensormodule|tuned|eeprom|actuator|ois|flash)"' | tr -d '\r'); do
	$A pull /vendor/lib64/camera/$f $UL/fw-camera/$f >/dev/null && echo "  $f"
done

echo "== device tree"
$A pull /sys/firmware/fdt $OUT/willow.dtb >/dev/null && ls -la $OUT/willow.dtb

echo "== cpufreq"
$A shell 'for c in /sys/devices/system/cpu/cpu[0-7]; do echo "$c: online=$(cat $c/online 2>/dev/null) cur=$(cat $c/cpufreq/cpuinfo_cur_freq 2>/dev/null) scaling=$(cat $c/cpufreq/scaling_cur_freq 2>/dev/null) gov=$(cat $c/cpufreq/scaling_governor 2>/dev/null) related=$(cat $c/cpufreq/related_cpus 2>/dev/null)"; echo "  freqs: $(cat $c/cpufreq/scaling_available_frequencies 2>/dev/null)"; done' | tr -d '\r' | tee $OUT/cpufreq.txt

echo "== OSM words (devmem)"
$A shell '
D=""
for t in devmem "busybox devmem" "toybox devmem"; do $t 0x0f521000 32 >/dev/null 2>&1 && D="$t" && break; done
if [ -z "$D" ]; then echo "no devmem here"; exit 0; fi
echo "with: $D"
for base in 0x0f521000 0x0f523000; do
	echo "-- $base"
	o=0
	while [ $o -lt 5120 ]; do
		if [ $o -lt 272 ] || [ $o -ge 784 ]; then
			v=$($D $(printf "0x%x" $((base + o))) 32 2>/dev/null)
			[ -n "$v" ] && [ "$v" != "0x00000000" ] && printf "  +%03x %s\n" $o $v
		fi
		o=$((o + 4))
	done
done' | tr -d '\r' | tee $OUT/osm_linux.txt

echo "== power supplies"
$A shell 'for p in /sys/class/power_supply/*; do echo "-- $p"; cat $p/uevent 2>/dev/null; done' | tr -d '\r' > $OUT/power_supply.txt
grep -E "^-- |CAPACITY=|VOLTAGE_NOW=|CURRENT_NOW=|CHARGE_FULL|CYCLE_COUNT=" $OUT/power_supply.txt | head -30

echo "== dmesg"
$A shell 'dmesg 2>/dev/null' | tr -d '\r' > $OUT/dmesg.txt
wc -l $OUT/dmesg.txt
grep -i -E "icnss|wlfw|cnss|qg|osm|cpufreq" $OUT/dmesg.txt | head -40
