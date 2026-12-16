#!/bin/bash
# Build the OpenGL ES bridge (userland/src/eagl.c, gl_osmesa.c: CoreAnimation's calls handed to Mesa) on the build
# host and bring it to ../willow-hackios-userland/gl-willow/, where build_root_apfs.py takes it from. Mesa itself
# (libOSMesa.8.dylib, tools/mk-mesa.sh) is taken as it was built. Half a minute.
#   WILLOW_BUILD_HOST=root@HOST tools/mk-willow-gl.sh
set -e
HOST="${WILLOW_BUILD_HOST:?the build host, root@ADDRESS}"
U="$(cd "$(dirname "$0")/../../willow-hackios-userland" && pwd)"
AT=/root/willow-build/gl
tar cf - -C "$U/userland" mkeagl.py src/eagl.c src/eagl_slots.txt src/gl_osmesa.c src/redwood_gl.h | ssh "$HOST" "
set -e
cd $AT; tar xf -; sed -i 's/\r\$//' mkeagl.py src/*.c src/*.h src/*.txt
export PATH=/root/willow-build/theos/toolchain/linux/iphone/bin:\$PATH
S=/root/willow-build/theos/sdks/iPhoneOS16.5.sdk
M=/root/willow-build/willow-hackios/xnu-deps/build/mesa/out
python3 mkeagl.py src/eagl_slots.txt \$M/gl.xml \$M/exported-gl.txt src/eagl.c > obj/eagl_gen.h
nice -n 10 clang -target arm64-apple-ios16.5 -isysroot \$S -O3 -dynamiclib -install_name /redwood/lib/libredwood-gl.dylib \
    -Iobj -framework CoreFoundation -framework IOKit -F\$S/System/Library/PrivateFrameworks -framework IOSurface -lobjc \
    \$M/libOSMesa.8.dylib -o obj/libredwood-gl.dylib src/eagl.c src/gl_osmesa.c 1>&2
ldid -S obj/libredwood-gl.dylib
tar cf - -C obj libredwood-gl.dylib" | tar xf - -C "$U/gl-willow"
ls -la "$U/gl-willow"
