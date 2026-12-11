import os
import shutil
import stat
import subprocess
import sys

def remove_readonly(func, path, exc):
    try:
        os.chmod(path, stat.S_IWRITE)
        func(path)
    except Exception:
        pass

def safe_rmtree(path):
    if not os.path.exists(path):
        return
    try:
        shutil.rmtree(path, onexc=remove_readonly)
    except TypeError:
        shutil.rmtree(path, onerror=remove_readonly)

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
IOS_DIR = os.path.join(BASE_DIR, "ios165")
USERLAND_DIR = os.path.join(BASE_DIR, "userland")
PREBUILT_DIR = os.path.join(BASE_DIR, "prebuilt", "userland")
TOOLS_APFS = os.path.join(BASE_DIR, "tools", "apfs")
MKAPFS = os.path.join(TOOLS_APFS, "mkapfs.py")

ROOTFS = os.path.join(IOS_DIR, "rootfs")
CRYPTEX = os.path.join(IOS_DIR, "cryptex")
CACHE = os.path.join(IOS_DIR, "20F66__iPhone10,3_6")
# iOS 16.5 (20F66), as ios165/fetch-from-ipsw.py takes it out of the IPSW: the whole image must be
# that one build, because libredwood's hooks are addresses in it (the 16.7.16 DMGs of redmi7aios
# left every hook "found ..., expected ...; left alone" and the screen black)
APP_CRYPTEX_DMG = os.path.join(BASE_DIR, "ios165", "cryptex-app.dmg")

OUT_ROOTFS_APFS = os.path.join(USERLAND_DIR, "rootfs.apfs")
OUT_OS_APFS = os.path.join(USERLAND_DIR, "cryptex_os.apfs")
OUT_SYSTEM_APFS = os.path.join(USERLAND_DIR, "system.apfs")

print("=== BUILDING FLASH SYSTEM APFS IMAGES ===")

# --- Step 1: Prepare Rootfs ---
print("[1/4] Preparing rootfs...")

# Put genuine Apple launchd at /sbin/launchd, launchd.ios, and launchd.darwin
os.makedirs(os.path.join(ROOTFS, "sbin"), exist_ok=True)
apple_launchd_src = os.path.join(IOS_DIR, "launchd")
for name in ["launchd", "launchd.ios", "launchd.darwin"]:
    dst = os.path.join(ROOTFS, "sbin", name)
    shutil.copy2(apple_launchd_src, dst)
    os.chmod(dst, 0o755)

# Make mount points
for d in ["redwood", "System/Volumes/iOS", "System/Cryptexes", "System/Volumes/Preboot", "System/Library/Caches", "private/preboot/Cryptexes/OS", "private/preboot/Cryptexes/App"]:
    os.makedirs(os.path.join(ROOTFS, d), exist_ok=True)

# Remove unwanted daemons from rootfs
for p in [
    os.path.join(ROOTFS, "System", "Library", "LaunchDaemons"),
    os.path.join(ROOTFS, "System", "Library", "NanoLaunchDaemons"),
    os.path.join(ROOTFS, "System", "Library", "LaunchAngels"),
    os.path.join(ROOTFS, "System", "Library", "xpc", "launchd.plist"),
]:
    if os.path.isfile(p) or os.path.islink(p):
        os.remove(p)
    elif os.path.isdir(p):
        safe_rmtree(p)
# ... but NanoLaunchDaemons and LaunchAngels stay, empty: init (flash_root) binds its own empty
# directory over each, and a bindfs onto a path that is not there fails (the "our launchd jobs" check)
for d in ["NanoLaunchDaemons", "LaunchAngels"]:
    os.makedirs(os.path.join(ROOTFS, "System", "Library", d), exist_ok=True)

# Prepare manifest with symlinks
manifest_src = os.path.join(IOS_DIR, "system.manifest")
with open(manifest_src, "r", encoding="utf-8", errors="surrogateescape") as f:
    lines = f.readlines()

# Drop Apple's entries for what we replace: a directory line for System/Library/LaunchDaemons would
# make mkapfs.py create a directory there first, and then our symlink (same path, S_IFLNK) is skipped.
# The launchd copies get their own 100755 lines below.
FILTERED = (
    "System/Library/LaunchDaemons",
    "System/Library/NanoLaunchDaemons",
    "System/Library/LaunchAngels",
    "System/Library/xpc/launchd.plist",
    "sbin/launchd",
    "sbin/launchd.ios",
    "sbin/launchd.darwin",
)

def manifest_path(l):
    f = l.rstrip("\r\n").split("\t")
    return f[3] if len(f) >= 4 else ""

def filtered(p):
    return any(p == x or p.startswith(x + "/") for x in FILTERED)

n_before = len(lines)
lines = [l if l.endswith("\n") else l + "\n" for l in lines if not filtered(manifest_path(l))]
print(f"  manifest: dropped {n_before - len(lines)} entries under {len(FILTERED)} replaced paths")

# Directories our symlinks live in, which Apple's image does not have, and the launchd copies
extra_dirs = [
    "40755\t0\t0\tredwood\t\n",
    "40755\t0\t0\tSystem/Library/NanoLaunchDaemons\t\n",
    "40755\t0\t0\tSystem/Library/LaunchAngels\t\n",
    "40755\t0\t0\tSystem/Library/Audio\t\n",
    "40755\t0\t0\tSystem/Library/Audio/Plug-Ins\t\n",
    "40755\t0\t0\tSystem/Library/Audio/Plug-Ins/HAL\t\n",
    "100755\t0\t0\tsbin/launchd\t\n",
    "100755\t0\t0\tsbin/launchd.ios\t\n",
    "100755\t0\t0\tsbin/launchd.darwin\t\n",
]
for d in extra_dirs:
    if d not in lines:
        lines.append(d)

# Everything on disk that Apple's manifest does not name would keep its NTFS mode (040777 / 100666):
# give it the mode a Unix build would (040755, 100755 for Mach-O / scripts, 100644 otherwise).
sys.path.insert(0, TOOLS_APFS)
import manifest_util
known = manifest_util.manifest_paths(lines)
unlisted = [l for l in manifest_util.tree_lines(ROOTFS, skip=FILTERED) if manifest_path(l) not in known]
print(f"  manifest: {len(unlisted)} on-disk paths not in system.manifest get Unix modes")
lines.extend(unlisted)

extra_links = [
    "120755\t0\t0\tSystem/Library/LaunchDaemons\t/redwood/LaunchDaemons\n",
    "120755\t0\t0\tSystem/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver\t/redwood/lib/RedwoodAudio.driver\n",
    "120755\t0\t0\tSystem/Library/Extensions/RedwoodMetal.bundle\t/redwood/lib/RedwoodMetal.bundle\n",
    "120755\t0\t0\tSystem/Cryptexes/OS\t/private/preboot/Cryptexes/OS\n",
    "120755\t0\t0\tSystem/Cryptexes/App\t/private/preboot/Cryptexes/App\n",
    "120755\t0\t0\tSystem/Volumes/Preboot\t/private/preboot\n",
    "120755\t0\t0\tSystem/Library/Caches/com.apple.dyld\t/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld\n",
]
for link in extra_links:
    if link not in lines:
        lines.append(link)

manifest_final = os.path.join(IOS_DIR, "system_with_links.manifest")
with open(manifest_final, "w", encoding="utf-8", errors="surrogateescape", newline="\n") as f:
    f.writelines(lines)

# Build rootfs.apfs (Container 0)
rebuild_rootfs = "--rebuild-rootfs" in sys.argv
if os.path.exists(OUT_ROOTFS_APFS) and not rebuild_rootfs:
    size_0 = os.path.getsize(OUT_ROOTFS_APFS) / (1024 * 1024)
    print(f"[2/4] rootfs.apfs already exists ({size_0:.2f} MB), skipping build (pass --rebuild-rootfs to force)...")
else:
    print("[2/4] Building rootfs.apfs (Container 0) with mkapfs.py -z...")
    if os.path.exists(OUT_ROOTFS_APFS):
        os.remove(OUT_ROOTFS_APFS)

    cmd = [sys.executable, MKAPFS, "-z", "-o", OUT_ROOTFS_APFS, f"System={ROOTFS},manifest={manifest_final}"]
    res = subprocess.run(cmd, capture_output=True, text=True)
    print(res.stdout)
    if res.stderr:
        print("stderr:", res.stderr)
    if not os.path.isfile(OUT_ROOTFS_APFS):
        sys.exit("FAILED: rootfs.apfs was not created!")
    size_0 = os.path.getsize(OUT_ROOTFS_APFS) / (1024 * 1024)
    print(f"Container 0 created: {size_0:.2f} MB")

# --- Step 2: Prepare OS Cryptex ---
print("[3/4] Preparing and building cryptex_os.apfs (Container 1)...")
os_tree = os.path.join(USERLAND_DIR, "flashboot.os")
if os.path.exists(os_tree):
    safe_rmtree(os_tree)
os.makedirs(os_tree, exist_ok=True)

if os.path.isdir(CRYPTEX):
    for item in os.listdir(CRYPTEX):
        src = os.path.join(CRYPTEX, item)
        dst = os.path.join(os_tree, item)
        if os.path.isdir(src):
            shutil.copytree(src, dst, dirs_exist_ok=True)
        else:
            shutil.copy2(src, dst)

dyld_dir = os.path.join(os_tree, "System", "Library", "Caches", "com.apple.dyld")
os.makedirs(dyld_dir, exist_ok=True)
for item in os.listdir(CACHE):
    if item.endswith(".symbols"):
        continue
    src = os.path.join(CACHE, item)
    dst = os.path.join(dyld_dir, item)
    try:
        os.link(src, dst)
    except Exception:
        shutil.copy2(src, dst)

if os.path.exists(OUT_OS_APFS):
    os.remove(OUT_OS_APFS)

# The IPSW extraction left libstdc++.6.dylib and libstdc++.dylib as 0-byte files: on iOS they are
# symlinks to libstdc++.6.0.9.dylib. Remove them so the manifest makes the links.
os_lib = os.path.join(os_tree, "usr", "lib")
for name in ["libstdc++.6.dylib", "libstdc++.dylib"]:
    p = os.path.join(os_lib, name)
    if os.path.isfile(p) and os.path.getsize(p) == 0:
        os.remove(p)

DYLD_REL = "System/Library/Caches/com.apple.dyld/"
READONLY_PLISTS = {"RestoreVersion.plist", "SystemVersion.plist"}

def cryptex_mode(rel, full):
    if rel.startswith(DYLD_REL):
        return (0o100755, 0, 80)
    if os.path.basename(rel) in READONLY_PLISTS:
        return (0o100444, 0, 0)
    return None  # 100755 for Mach-O, 100644 otherwise

os_lines = manifest_util.tree_lines(os_tree, file_mode=cryptex_mode)
os_lines += [
    "120755\t0\t0\tusr/lib/libstdc++.6.dylib\tlibstdc++.6.0.9.dylib\n",
    "120755\t0\t0\tusr/lib/libstdc++.dylib\tlibstdc++.6.dylib\n",
]
os_manifest = os.path.join(USERLAND_DIR, "cryptex_os.manifest")
with open(os_manifest, "w", encoding="utf-8", errors="surrogateescape", newline="\n") as f:
    f.writelines(os_lines)
n_exec = sum(1 for l in os_lines if l.startswith("100755\t0\t0\t"))
print(f"  cryptex_os.manifest: {len(os_lines)} entries, {n_exec} executables (Mach-O), dyld caches 100755 0 80")

cmd_os = [sys.executable, MKAPFS, "-z", "-o", OUT_OS_APFS, f"OS={os_tree},manifest={os_manifest}"]
res_os = subprocess.run(cmd_os, capture_output=True, text=True)
print(res_os.stdout)
if res_os.stderr:
    print("stderr:", res_os.stderr)
if not os.path.isfile(OUT_OS_APFS):
    sys.exit("FAILED: cryptex_os.apfs was not created!")
size_1 = os.path.getsize(OUT_OS_APFS) / (1024 * 1024)
print(f"Container 1 created: {size_1:.2f} MB")

# Clean up temporary os_tree
safe_rmtree(os_tree)

# --- Step 3: Concatenate Containers into system.apfs ---
print("[4/4] Concatenating Containers 0, 1, and 2 into system.apfs...")
if os.path.exists(OUT_SYSTEM_APFS):
    os.remove(OUT_SYSTEM_APFS)

with open(OUT_SYSTEM_APFS, "wb") as out:
    # Container 0: rootfs.apfs
    with open(OUT_ROOTFS_APFS, "rb") as f0:
        shutil.copyfileobj(f0, out)
    # Container 1: cryptex_os.apfs
    with open(OUT_OS_APFS, "rb") as f1:
        shutil.copyfileobj(f1, out)
    # Container 2: App cryptex DMG
    with open(APP_CRYPTEX_DMG, "rb") as f2:
        shutil.copyfileobj(f2, out)

total_size_mb = os.path.getsize(OUT_SYSTEM_APFS) / (1024 * 1024)
print(f"=== ALL DONE! system.apfs is ready: {total_size_mb:.2f} MB ===")
