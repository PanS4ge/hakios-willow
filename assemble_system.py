import os
import shutil
import stat
import subprocess
import sys

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
IOS_DIR = os.path.join(BASE_DIR, "ios165")
SYSROOT_DIR = os.path.join(BASE_DIR, "sysroot")
ROOTFS_DIR = os.path.join(IOS_DIR, "rootfs")
CACHE_DIR = os.path.join(IOS_DIR, "20F66__iPhone10,3_6")
CRYPTEX_DIR = os.path.join(IOS_DIR, "cryptex")
CRYPTEX_APP_DIR = os.path.join(IOS_DIR, "cryptex-app")
MANIFEST = os.path.join(IOS_DIR, "system.manifest")
OUTPUT_IMG = os.path.join(BASE_DIR, "userland", "system.apfs")
PREBUILT_DIR = os.path.join(BASE_DIR, "prebuilt", "userland")

print("Assembling sysroot...")

# 1. Prepare sysroot directory
if os.path.exists(SYSROOT_DIR):
    shutil.rmtree(SYSROOT_DIR)
os.makedirs(SYSROOT_DIR, exist_ok=True)

# 2. Hardlink/copy files from rootfs to sysroot
print("Copying/linking rootfs into sysroot...")
for root, dirs, files in os.walk(ROOTFS_DIR):
    rel = os.path.relpath(root, ROOTFS_DIR)
    target_dir = os.path.join(SYSROOT_DIR, rel)
    os.makedirs(target_dir, exist_ok=True)
    for f in files:
        src = os.path.join(root, f)
        dst = os.path.join(target_dir, f)
        try:
            os.link(src, dst)
        except Exception:
            shutil.copy2(src, dst)

# 3. Clean and prepare sysroot paths
for path in [
    os.path.join(SYSROOT_DIR, "System", "Library", "LaunchDaemons"),
    os.path.join(SYSROOT_DIR, "System", "Library", "NanoLaunchDaemons"),
    os.path.join(SYSROOT_DIR, "System", "Library", "LaunchAngels"),
    os.path.join(SYSROOT_DIR, "System", "Library", "xpc", "launchd.plist"),
]:
    if os.path.isfile(path) or os.path.islink(path):
        os.remove(path)
    elif os.path.isdir(path):
        shutil.rmtree(path)

os.makedirs(os.path.join(SYSROOT_DIR, "redwood"), exist_ok=True)
os.makedirs(os.path.join(SYSROOT_DIR, "sbin"), exist_ok=True)
os.makedirs(os.path.join(SYSROOT_DIR, "System", "Volumes", "iOS"), exist_ok=True)

staged = os.path.join(SYSROOT_DIR, "private", "var", "staged_system_apps")
if os.path.isdir(staged):
    apps_dir = os.path.join(SYSROOT_DIR, "Applications")
    for app in os.listdir(staged):
        shutil.move(os.path.join(staged, app), os.path.join(apps_dir, app))
    shutil.rmtree(os.path.join(SYSROOT_DIR, "private", "var"))

shutil.copy2(os.path.join(PREBUILT_DIR, "stage0"), os.path.join(SYSROOT_DIR, "sbin", "launchd"))

# 4. Integrate Cryptex OS and dyld shared cache
print("Integrating Cryptex OS and dyld shared cache...")
cryptex_os_dest = os.path.join(SYSROOT_DIR, "System", "Cryptexes", "OS")
os.makedirs(cryptex_os_dest, exist_ok=True)
if os.path.isdir(CRYPTEX_DIR):
    for item in os.listdir(CRYPTEX_DIR):
        src = os.path.join(CRYPTEX_DIR, item)
        dst = os.path.join(cryptex_os_dest, item)
        if os.path.isdir(src):
            shutil.copytree(src, dst, dirs_exist_ok=True)
        else:
            shutil.copy2(src, dst)

dyld_dest = os.path.join(cryptex_os_dest, "System", "Library", "Caches", "com.apple.dyld")
os.makedirs(dyld_dest, exist_ok=True)
for item in os.listdir(CACHE_DIR):
    if item.endswith(".symbols"):
        continue
    src = os.path.join(CACHE_DIR, item)
    dst = os.path.join(dyld_dest, item)
    try:
        os.link(src, dst)
    except Exception:
        shutil.copy2(src, dst)

print("Integrating Cryptex App...")
cryptex_app_dest = os.path.join(SYSROOT_DIR, "System", "Cryptexes", "App")
os.makedirs(cryptex_app_dest, exist_ok=True)
if os.path.isdir(CRYPTEX_APP_DIR):
    for item in os.listdir(CRYPTEX_APP_DIR):
        src = os.path.join(CRYPTEX_APP_DIR, item)
        dst = os.path.join(cryptex_app_dest, item)
        if os.path.isdir(src):
            shutil.copytree(src, dst, dirs_exist_ok=True)
        else:
            shutil.copy2(src, dst)

# 5. Append symlinks to system.manifest
with open(MANIFEST, "r", encoding="utf-8") as f:
    manifest_lines = f.readlines()

extra_symlinks = [
    "120755\t0\t0\tSystem/Library/LaunchDaemons\t/redwood/LaunchDaemons\n",
    "120755\t0\t0\tSystem/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver\t/redwood/lib/RedwoodAudio.driver\n",
    "120755\t0\t0\tSystem/Library/Extensions/RedwoodMetal.bundle\t/redwood/lib/RedwoodMetal.bundle\n",
]
for link in extra_symlinks:
    if link not in manifest_lines:
        manifest_lines.append(link)

final_manifest = os.path.join(BASE_DIR, "final_system.manifest")
with open(final_manifest, "w", encoding="utf-8") as f:
    f.writelines(manifest_lines)

print(f"Assembly complete! Final manifest: {final_manifest}")
