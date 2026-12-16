#!/bin/bash
# Build the driver of the Redmi Note 8T's Wi-Fi radio for our kernel: ath10k, Linux's driver for
# the WCN3990 (and its PCI kin), on the layer that upstream made for ath11k (wifi/lx; what that is
# and where FreeBSD's headers come from: tools/mk-ath11k.sh, whose archives and headers are used).
#
#   Linux's ath10k     drivers/net/wireless/ath/ath10k and ath/regd.c of the same pinned Linux
#                      (ISC), with wifi/lx/ath10k/*.patch on top: what this phone's firmware
#                      (WLAN.HL.3.0.2) wants otherwise than the one the driver was written for
#   not built          its bus and its QMI (snoc.c, qmi.c): wifi/lx/src/lx_snoc.c has what is needed of
#                      the first, and the kernel's bsd/dev/willow_wlan.c the conversation of the second
#
# What comes out, in xnu-deps/build/ath10k: out/ath10k.o, the object for the kernel (xnu-build.sh takes
# it before the other one); out/stubs.txt, which of the driver's functions only say their name.
#
# usage: tools/mk-ath10k.sh
set -e
ROOT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
"$ROOT/tools/mk-ath11k.sh" freebsd
eval "$(grep -m2 -E '^(VERSION|SHA256)=' "$ROOT/tools/mk-ath11k.sh")"
A=$ROOT/xnu-deps/build/ath11k
B=$ROOT/xnu-deps/build/ath10k
W=$ROOT/wifi/lx
S=$A/freebsd/sys
ATH=drivers/net/wireless/ath
mkdir -p "$B"
cd "$B"

PATCHES=$(cat "$W"/ath10k/*.patch 2>/dev/null | sha256sum | cut -d' ' -f1)
if [ "$(cat src/.release 2>/dev/null)" != "$VERSION $SHA256 $PATCHES" ]; then
	echo "$SHA256  $A/linux-$VERSION.tar.xz" | sha256sum -c --quiet
	rm -rf src unpacked
	mkdir unpacked
	tar xJf "$A/linux-$VERSION.tar.xz" -C unpacked --strip-components=1 linux-$VERSION/$ATH/ath10k \
		$(for f in ath.h regd.c regd.h regd_common.h reg.h spectral_common.h dfs_pattern_detector.h; do
			echo linux-$VERSION/$ATH/$f; done)
	# every file must say itself that it may be used so: the licence is checked, not assumed
	for f in unpacked/$ATH/ath10k/*.[ch] unpacked/$ATH/*.[ch]; do
		case "$(head -16 "$f")" in
		*"SPDX-License-Identifier: ISC"*|*"SPDX-License-Identifier: BSD-3-Clause-Clear"*) ;;
		*"Permission to use, copy, modify, and/or distribute this software"*) ;;      # (ISC, spelt out)
		*) echo "mk-ath10k.sh: $f does not carry the licence expected" >&2; exit 1 ;;
		esac
	done
	mv unpacked/$ATH src
	rm -rf unpacked
	for p in "$W"/ath10k/*.patch; do
		[ -f "$p" ] && tr -d '\r' < "$p" | patch -s --no-backup-if-mismatch -d src -p1
	done
	echo "$VERSION $SHA256 $PATCHES" > src/.release
fi

DRIVER="core ce htc htt htt_rx htt_tx txrx wmi wmi-tlv mac hw p2p"
OURS="lx_base lx_wpa lx_80211 lx_snoc"
CC="clang -target arm64-apple-ios16.5"
LD=$ROOT/xnu-deps/host/bin/ld64
CFLAGS="-mkernel -mgeneral-regs-only -fno-builtin -fno-common -ffreestanding -fno-strict-aliasing
	-funsigned-char -nostdinc -std=gnu17 -O2 -g -w
	-D__FreeBSD__=15 -D_KERNEL -DKLD_MODULE -DHAVE_KERNEL_OPTION_HEADERS -include opt_global.h
	-I$W/include10k -I$W/include -I$A/gen -I$S -I$S/contrib/ck/include
	-I$S/compat/linuxkpi/common/include -I$S/compat/linuxkpi/dummy/include
	-include $S/compat/linuxkpi/common/include/linux/kconfig.h -DLINUXKPI_VERSION=70000"
DFLAGS="-Isrc/ath10k -Isrc -include $W/include/lx_prelude.h -DCONFIG_ATH10K_SNOC -DCONFIG_ATH10K_DEBUG
	-DLX_ATH10K -DKBUILD_MODNAME=\"ath10k\""
source "$ROOT/xnu-env.sh"
for h in lx qmi; do
	[ -f "$XNU_SRC/bsd/sys/redwood_$h.h" ] || { echo "mk-ath10k.sh: the kernel tree has no bsd/sys/redwood_$h.h" >&2; exit 1; }
done
DFLAGS="$DFLAGS -DLX_REDWOOD_LX_H=\"$XNU_SRC/bsd/sys/redwood_lx.h\" -DLX_REDWOOD_QMI_H=\"$XNU_SRC/bsd/sys/redwood_qmi.h\""
mkdir -p obj out
rm -f obj/*.err
compile() {		# compile SOURCE OBJECT [FLAGS]: only when the object is older than anything it was made of
	local src=$1 obj=$2
	shift 2
	if [ -f "$obj" ] && [ -f "$obj.d" ] && [ -z "$(find $(sed -e 's/^[^:]*://' -e 's/\\$//' "$obj.d") "$0" -newer "$obj" 2>/dev/null | head -1)" ]; then
		return
	fi
	$CC $CFLAGS "$@" -MMD -MF "$obj.d" -c "$src" -o "$obj" 2> "$obj.err" || rm -f "$obj"
}
for f in $DRIVER; do compile src/ath10k/$f.c obj/ath10k_$f.o $DFLAGS & done
compile src/regd.c obj/ath_regd.o $DFLAGS &
for f in $OURS; do compile "$W"/src/$f.c obj/$f.o $DFLAGS -I$W/src & done
wait
bad=
for f in obj/*.err; do
	[ -s "$f" ] && [ ! -f "${f%.err}" ] && { echo "--- $(basename "$f" .o.err)"; grep -m${ERRORS:-6} -A3 "error:" "$f"; bad=1; }
done
[ -z "$bad" ] || exit 1
OBJECTS=$(for f in $DRIVER; do echo obj/ath10k_$f.o; done; echo obj/ath_regd.o; for f in $OURS; do echo obj/$f.o; done)

# --- one object, as tools/mk-ath11k.sh ties it (there is the account of the three kinds of missing names)
KERNEL="memcmp memcpy memmove memset strcmp strncmp strlen strchr strrchr strlcpy strlcat bzero
	snprintf vsnprintf __stack_chk_fail __stack_chk_guard"
$LD -r -arch arm64 $OBJECTS -o out/all.o 2> out/ld.err || { cat out/ld.err; exit 1; }
llvm-nm -u --format=just-symbols out/all.o | sed 's/^_//' | sort > out/undefined.txt
: > out/stubs.txt
: > out/stubs.s
missing=
for s in $(cat out/undefined.txt); do
	case " $(echo $KERNEL) " in *" $s "*) continue ;; esac
	case $s in
	lx_os_*|section\$*) continue ;;
	ath10k_*|__ath10k_*|ath_*) ;;
	*) echo "mk-ath10k.sh: nothing defines $s" >&2; missing=1; continue ;;
	esac
	echo $s >> out/stubs.txt
	printf '\t.globl _%s\n_%s:\n\tadrp x0, 1f@PAGE\n\tadd x0, x0, 1f@PAGEOFF\n\tb _lx_stub\n\t.cstring\n1:\t.asciz "%s"\n\t.text\n\t.p2align 2\n' \
		$s $s $s >> out/stubs.s
done
[ -z "$missing" ] || exit 1
$CC -c out/stubs.s -o out/stubs.o
printf '_lx_prepare\n_lx_start\n_lx_stop\n_lx_transmit\n' > out/exported.txt
$LD -r -arch arm64 -exported_symbols_list out/exported.txt out/all.o out/stubs.o -o out/ath10k.o 2> out/ld.err ||
	{ cat out/ld.err; exit 1; }
rm -f out/all.o
echo "mk-ath10k.sh: out/ath10k.o: $(llvm-size out/ath10k.o | awk 'NR == 2 { print $1 + $2 }') bytes of code and data;" \
	"$(wc -l < out/stubs.txt) functions are stubs (out/stubs.txt)"
