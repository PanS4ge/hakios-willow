#!/usr/bin/env python3
"""Copy iOS's launchd job definitions out of the root filesystem DMG of the IPSW.

usage: extract-jobs.py [ROOTFS_DMG]

ios165/jobsrc/System/Library/{LaunchDaemons,LaunchAngels,NanoLaunchDaemons} and xpc/launchd.plist become
what Apple's volume has there (7-Zip reads the LZFSE DMG and the APFS in it), and ios165/rootfs.paths a
listing of every path of that volume ("Path = x", the format mkjobs.py --root-volume reads), made from
ios165/system.manifest.

build_flash_system.py takes these directories out of ios165/rootfs (the system image links
LaunchDaemons to /redwood/LaunchDaemons), so build_root_apfs.py's mkjobs.py reads them from here.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_DMG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rootfs.dmg")  # iOS 16.5 (20F66), fetch-from-ipsw.py
SEVENZIP = r"C:\Program Files\7-Zip\7z.exe"
DEST = os.path.join(HERE, "jobsrc")
LISTING = os.path.join(HERE, "rootfs.paths")
WANT = ["System/Library/LaunchDaemons/*", "System/Library/LaunchAngels/*",
        "System/Library/NanoLaunchDaemons/*", "System/Library/xpc/launchd.plist"]


def main(dmg):
    if os.path.exists(DEST):
        shutil.rmtree(DEST)
    # 7-Zip exits 2 on every LZBITMAP file ("Unsupported Method"); unzbm.py expands them and fails if it cannot
    subprocess.run([SEVENZIP, "x", "-y", "-o" + DEST, dmg] + WANT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run([sys.executable, os.path.join(HERE, "..", "tools", "unzbm", "unzbm.py"), DEST], check=True)
    for d in ["LaunchDaemons", "LaunchAngels", "NanoLaunchDaemons"]:
        p = os.path.join(DEST, "System", "Library", d)
        print(f"  System/Library/{d}: {len(os.listdir(p)) if os.path.isdir(p) else 0} files")

    with open(os.path.join(HERE, "system.manifest"), "rb") as m, open(LISTING, "wb") as out:
        n = 0
        for raw in m:
            f = raw.rstrip(b"\r\n").split(b"\t")
            if len(f) >= 4 and f[3]:
                out.write(b"Path = " + f[3] + b"\n")
                n += 1
    print(f"extract-jobs.py: jobs in {DEST}; {n} paths of the volume in {LISTING}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else DEFAULT_DMG)
