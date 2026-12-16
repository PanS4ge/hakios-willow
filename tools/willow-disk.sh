#!/bin/bash
# willow-disk.sh [--again|--check]: the two empty HFS+ volumes iOS's data lives in with var_disk=1 (the phone in OrangeFox).
#
#   willow_jb     4 GiB from byte 24 GiB of userdata    /private/preboot/jb-rw: what Sileo installs
#   willow_data   from 28 GiB to userdata's end         /private/var: everything else
#
# The same places as ufs_volumes in xnu/files/bsd/dev/redwood_ufs.c. Nothing below 24 GiB is written: var_store's archive
# (two slots from 8 and 16 GiB) stays, and the first boot with var_disk=1 unpacks it into the new volumes (init.c).
#
#   --check   only say what is there
#   --again   make them anew although there are some: WHAT iOS KEPT IN THEM IS GONE, the archive goes in again
set -u
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
A="adb ${WILLOW_SERIAL:+-s $WILLOW_SERIAL}"
DEVICE=115091684864                             # userdata, as the kernel and the loader know it
JB_AT=$(( 24 << 30 )); JB=$(( 4 << 30 ))
DATA_AT=$(( 28 << 30 )); DATA=$(( DEVICE / 4096 * 4096 - DATA_AT ))
P=/dev/block/by-name/userdata
OUT=out/willow-disk
MODE=${1:-}
case $MODE in ''|--again|--check|--files) ;; *) echo "usage: $0 [--again|--check]"; exit 2 ;; esac

files() {
	mkdir -p $OUT
	python tools/mkhfs.py --size $JB --name Packages --at $JB_AT --device-size $DEVICE -o $OUT/jb || exit 1
	python tools/mkhfs.py --size $DATA --name Data --catalog 32 --at $DATA_AT --device-size $DEVICE -o $OUT/data || exit 1
}
[ "$MODE" = --files ] && { files; exit 0; }     # (only the files, for looking at them without a phone)

[ "$($A get-state 2>/dev/null | tr -d '\r')" = recovery ] || { echo "the phone is not in OrangeFox"; exit 1; }
SIZE=$($A shell blockdev --getsize64 $P | tr -d '\r')
[ "$SIZE" = $DEVICE ] || { echo "userdata is $SIZE bytes, not $DEVICE: not this phone as I know it"; exit 1; }
if $A shell "grep ' /data ' /proc/mounts | grep -q /dev/block"; then
	echo "OrangeFox has /data mounted: nothing is written under it"; exit 1
fi
there() {                                       # AT: is there an HFSX volume ("HX" in its header)?
	[ "$($A shell "dd if=$P bs=512 skip=$(( $1 / 512 + 2 )) count=1 2>/dev/null | head -c 2" | tr -d '\r\n\0')" = HX ]
}
have=0
there $JB_AT && { echo "willow_jb: a volume is there"; have=1; } || echo "willow_jb: no volume"
there $DATA_AT && { echo "willow_data: a volume is there"; have=1; } || echo "willow_data: no volume"
[ "$MODE" = --check ] && exit 0
if [ $have = 1 ] && [ "$MODE" != --again ]; then
	echo "left as it is (--again makes them anew; what iOS keeps in them would be gone)"; exit 0
fi
files
$A shell "rm -rf /tmp/willow-disk; mkdir -p /tmp/willow-disk" || exit 1
for f in jb.head jb.tail jb.sh data.head data.tail data.sh; do
	$A push $OUT/$f /tmp/willow-disk/$f >/dev/null || exit 1
done
for v in jb data; do
	$A shell "sh /tmp/willow-disk/$v.sh $P 2>&1" | tr -d '\r' | tail -1 | tee $OUT/said.txt
	grep -q "^mkhfs: written" $OUT/said.txt || { echo "willow_$v: NOT MADE"; exit 1; }
done
$A shell "rm -rf /tmp/willow-disk"
echo "both volumes are there, empty: the next boot with var_disk=1 fills them"
