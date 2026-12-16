#!/bin/bash
# Build willow's own programs for iOS itself, on the build host (theos's clang and the iPhoneOS 16.5 SDK):
#   libwillow-settings.dylib    the entry "HackiOS Willow" at the end of Settings    (userland/src/willow_settings.m)
#   libwillow-store.dylib       SideStore as the App Store: installs through TrollStore (userland/src/willow_store.m)
#   willowd                     Low Power Mode, notes from the computer, the known Wi-Fi joined (userland/src/willowd.m)
# and bring them to ../willow-hackios-userland/willow-ios/, where build_root_apfs.py takes them from.
#   WILLOW_BUILD_HOST=root@HOST tools/mk-willow-ios.sh
set -e
HOST="${WILLOW_BUILD_HOST:?the build host, root@ADDRESS}"
U="$(cd "$(dirname "$0")/../../willow-hackios-userland" && pwd)"
AT=/root/willow-build/willow-ios
mkdir -p "$U/willow-ios"
tar cf - -C "$U/userland/src" willow_settings.m willow_store.m willowd.m willowd.xml | ssh "$HOST" "
set -e
rm -rf $AT; mkdir -p $AT; cd $AT; tar xf -
export PATH=/root/willow-build/theos/toolchain/linux/iphone/bin:\$PATH
S=/root/willow-build/theos/sdks/iPhoneOS16.5.sdk
C=\"nice -n 10 clang -target arm64-apple-ios16.0 -isysroot \$S -Os -Wall -Wextra\"
\$C -fobjc-arc -dynamiclib -install_name /redwood/lib/libwillow-settings.dylib \
    -o libwillow-settings.dylib willow_settings.m -framework Foundation -framework UIKit -framework CoreGraphics \
    -F\$S/System/Library/PrivateFrameworks -framework Preferences 1>&2
\$C -fblocks -fobjc-arc -o willowd willowd.m -F\$S/System/Library/PrivateFrameworks -framework Foundation -framework MobileWiFi 1>&2
\$C -fobjc-arc -dynamiclib -install_name /redwood/lib/libwillow-store.dylib \
    -o libwillow-store.dylib willow_store.m -framework Foundation -framework UIKit -framework CoreData \
    -framework MobileCoreServices -framework UserNotifications 1>&2
ldid -S libwillow-settings.dylib; ldid -S libwillow-store.dylib; ldid -Swillowd.xml willowd
tar cf - libwillow-settings.dylib libwillow-store.dylib willowd" | tar xf - -C "$U/willow-ios"
ls -la "$U/willow-ios"
