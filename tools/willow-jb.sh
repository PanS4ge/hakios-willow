#!/bin/bash
# willow-jb.sh [IMAGE]: the package manager's prefix (Sileo, SideStore) onto the system partition, the phone in OrangeFox.
#
# IMAGE is jb.apfs (../willow-hackios-userland/tools/mk-jb.sh, then tools/apfs/mkapfs.py -z -o jb.apfs procursus=...); it
# is container 3 of the partition, right behind system.apfs, and iOS mounts it read-only on /private/preboot/jb.
# An application that is new in it is put into the prefix on the phone by prep.sh at the next start.
set -u
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
A="adb ${WILLOW_SERIAL:+-s $WILLOW_SERIAL}"
IMG=${1:-../willow-hackios-userland/jb/jb.apfs}
AT=610260                                       # in blocks of 4096: where system.apfs ends
P=/dev/block/by-name/system
[ "$($A get-state 2>/dev/null | tr -d '\r')" = recovery ] || { echo "the phone is not in OrangeFox"; exit 1; }
S=$(stat -c %s "$IMG") || exit 1
[ $(( S % 4096 )) = 0 ] && [ "$(dd if="$IMG" bs=1 skip=32 count=4 2>/dev/null)" = NXSB ] || { echo "$IMG is no APFS container"; exit 1; }
SIZE=$($A shell blockdev --getsize64 $P | tr -d '\r')
[ $(( AT * 4096 + S )) -le "$SIZE" ] || { echo "it does not fit: the partition is $SIZE bytes"; exit 1; }
THERE=$($A shell "dd if=$P bs=4096 skip=$AT count=1 2>/dev/null | dd bs=1 skip=32 count=4 2>/dev/null" | tr -d '\r\0')
[ "$THERE" = NXSB ] || [ "${WILLOW_JB_FIRST:-}" = 1 ] || {
	echo "there is no container at block $AT of system (WILLOW_JB_FIRST=1 writes the first one)"; exit 1; }
WANT=$(sha256sum "$IMG" | cut -c1-16)
$A push "$IMG" /tmp/jb.apfs >/dev/null || exit 1
GOT=$($A shell "dd if=/tmp/jb.apfs of=$P bs=4096 seek=$AT conv=notrunc 2>/dev/null; sync; rm -f /tmp/jb.apfs
	dd if=$P bs=4096 skip=$AT count=$(( S / 4096 )) 2>/dev/null | sha256sum | cut -c1-16" | tr -d '\r')
[ "$GOT" = "$WANT" ] || { echo "it does not read back: $GOT, not $WANT"; exit 1; }
echo "the prefix is on the phone: $S bytes, $WANT"
