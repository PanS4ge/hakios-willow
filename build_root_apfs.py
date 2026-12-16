import os
import shutil
import stat
import subprocess
import sys

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
USERLAND_DIR = os.path.join(BASE_DIR, "userland")
PREBUILT_DIR = os.path.join(BASE_DIR, "prebuilt", "userland")
IOS_DIR = os.path.join(BASE_DIR, "ios165")
ROOT_DIR = os.path.join(USERLAND_DIR, "root")
MKAPFS = os.path.join(BASE_DIR, "tools", "apfs", "mkapfs.py")

print("Building root.apfs...")

if os.path.exists(ROOT_DIR):
    shutil.rmtree(ROOT_DIR)

for d in ["sbin", "bin", "etc", "share", "LaunchDaemons", "lib", "dev", "private/var", "empty", "xpc", "hal", "flash", "private/preboot", "Cryptexes/OS", "Cryptexes/App"]:
    os.makedirs(os.path.join(ROOT_DIR, d), exist_ok=True)

# 1. Binaries from prebuilt
# init built from userland/src (userland/build_static.sh) when there is one: the prebuilt copy is older
# than the source and has no var_disk (HFS+ /private/var on the flash)
init_src = os.path.join(USERLAND_DIR, "obj", "init")
if not os.path.isfile(init_src):
    init_src = os.path.join(PREBUILT_DIR, "init")
print(f"  init: {init_src}")
for target in ["init", "launchd", "launchd.ios", "launchd.darwin"]:
    dst = os.path.join(ROOT_DIR, "sbin", target)
    shutil.copy2(init_src, dst)
    os.chmod(dst, 0o755)

if os.path.isfile(os.path.join(PREBUILT_DIR, "stage0")):
    p = os.path.join(ROOT_DIR, "sbin", "stage0")
    shutil.copy2(os.path.join(PREBUILT_DIR, "stage0"), p)
    os.chmod(p, 0o755)

for b in ["child", "var_store", "rcon", "hello_dyn", "svc_test", "surf_test", "cpu_test", "mg_test", "rwtouch", "net_test", "willow_scale", "willow_boot"]:
    # built from userland/src by userland/build_static.sh when there is one (var_store: the store on userdata)
    p = os.path.join(USERLAND_DIR, "obj", b)
    if not os.path.isfile(p):
        p = os.path.join(PREBUILT_DIR, b)
    if os.path.isfile(p):
        dst = os.path.join(ROOT_DIR, "bin", b)
        shutil.copy2(p, dst)
        os.chmod(dst, 0o755)

# willow's own programs for iOS, built on the build host (../willow-hackios/tools/mk-willow-ios.sh) into willow-ios/;
# without a build of one's own, the prebuilt ones
WILLOW_IOS = os.path.join(BASE_DIR, "willow-ios")

def willow_ios(name):
    for d in (WILLOW_IOS, PREBUILT_DIR):
        if os.path.isfile(os.path.join(d, name)):
            return os.path.join(d, name)
    return None

# willowd: iOS's Low Power Mode passed on to the kernel's governors (userland/src/willowd.m)
if willow_ios("willowd"):
    shutil.copy2(willow_ios("willowd"), os.path.join(ROOT_DIR, "bin", "willowd"))
    os.chmod(os.path.join(ROOT_DIR, "bin", "willowd"), 0o755)

# 2. Libraries
for lib in ["libredwood.dylib", "libredwood-sb.dylib", "libredwood-media.dylib", "libredwood-app.dylib", "libredwood-tweaks.dylib"]:
    p = os.path.join(PREBUILT_DIR, lib)
    if os.path.isfile(p):
        shutil.copy2(p, os.path.join(ROOT_DIR, "lib", lib))

# 3. /etc configs
shutil.copy2(os.path.join(USERLAND_DIR, "rc.launchd"), os.path.join(ROOT_DIR, "etc", "rc"))
# (no etc/rc.jobs and no com.redwood.demo job: the test programs and the fake swipe it ran are not
# wanted on a normal boot)

# the page Willow at the end of Settings (userland/src/willow_settings.m). One library to a program: it opens
# the tweak loader, which has the place when the page is not there
settings_lib = "libredwood-tweaks.dylib"
if willow_ios("libwillow-settings.dylib"):
    settings_lib = "libwillow-settings.dylib"
    shutil.copy2(willow_ios(settings_lib), os.path.join(ROOT_DIR, "lib", settings_lib))
print(f"  Settings: {settings_lib}")

# SideStore as this phone's App Store, installing through TrollStore (userland/src/willow_store.m)
store_line = ""
if willow_ios("libwillow-store.dylib"):
    shutil.copy2(willow_ios("libwillow-store.dylib"), os.path.join(ROOT_DIR, "lib", "libwillow-store.dylib"))
    store_line = "/redwood/lib/libwillow-store.dylib SideStore\n"
    # this port's own source of applications, until it is published (tools/store/willow-apps.py makes it)
    os.makedirs(os.path.join(ROOT_DIR, "share", "willow"), exist_ok=True)
    shutil.copy2(os.path.join(BASE_DIR, "store", "willow-apps.json"), os.path.join(ROOT_DIR, "share", "willow"))

inject_conf = f"""/redwood/lib/libredwood.dylib backboardd containermanagerd containermanagerd_system
/redwood/lib/libredwood-sb.dylib SpringBoard
/redwood/lib/libredwood-media.dylib mediaserverd
/redwood/lib/libredwood-app.dylib Sileo
/redwood/lib/{settings_lib} Preferences
{store_line}"""
with open(os.path.join(ROOT_DIR, "etc", "inject.conf"), "w", encoding="utf-8", newline="\n") as f:
    f.write(inject_conf)

with open(os.path.join(ROOT_DIR, "etc", "motd"), "w", encoding="utf-8", newline="\n") as f:
    f.write("Darwin Willow iOS 16.5 (SM6125 Trinket)\n")

# 4. Pattern binary
pattern = bytes((i * 31 + (i >> 8)) & 0xff for i in range(300000))
with open(os.path.join(ROOT_DIR, "share", "pattern.bin"), "wb") as f:
    f.write(pattern)

# 5. LaunchDaemons (custom): only those whose program is in this image (/redwood/...)
import plistlib
for p in ["com.redwood.wifi.plist", "com.redwood.thermald.plist", "com.redwood.varstore.plist", "com.redwood.rcon.plist", "com.willow.jb.plist", "com.willow.boot.plist",
          "com.willow.lowpower.plist"] + (["com.willow.usbnet.plist"] if os.environ.get("USBNET") else []):
    src = os.path.join(USERLAND_DIR, p)
    if not os.path.isfile(src):
        continue
    with open(src, "rb") as f:
        job = plistlib.load(f)
    program = job.get("Program") or job["ProgramArguments"][0]
    if program.startswith("/redwood/") and not os.path.isfile(os.path.join(ROOT_DIR, *program[len("/redwood/"):].split("/"))):
        print(f"  job {p}: {program} is not in the image, left out")
        continue
    shutil.copy2(src, os.path.join(ROOT_DIR, "LaunchDaemons", p))

# (userland/test_jobs is no longer copied: its five com.apple.* plists are broken binary plists that
# launchd refused with "Invalid property list" in Run 29; mkjobs.py below makes those jobs properly.)

# 6. Stock iOS jobs via mkjobs.py, from Apple's job definitions as ios165/extract-jobs.py copied them
# out of the rootfs DMG (build_flash_system.py removes System/Library/LaunchDaemons from ios165/rootfs).
# The root is Apple's whole volume on the flash, so "is the program there" is judged by the listing of
# that volume (--root-volume ios165/rootfs.paths), as userland/build.sh does with FLASHBOOT=1.
# The list is build.sh's IOS_JOBS (+ wifid); --rest adds every other job, started on demand only.
JOBSRC = os.path.join(IOS_DIR, "jobsrc")
ROOT_VOLUME_LISTING = os.path.join(IOS_DIR, "rootfs.paths")
if not os.path.isdir(os.path.join(JOBSRC, "System", "Library", "LaunchDaemons")):
    sys.exit("FAILED: no iOS job definitions; run ios165/extract-jobs.py first")
ios_jobs = """
    com.apple.notifyd com.apple.cfprefsd.xpc.daemon com.apple.cfprefsd.xpc.daemon.system com.apple.logd
    com.apple.syslogd com.apple.distnoted.xpc.daemon com.apple.diagnosticd com.apple.fseventsd
    com.apple.containermanagerd com.apple.containermanagerd.system com.apple.runningboardd
    com.apple.backboardd com.apple.mobile.usermanagerd com.apple.mobilegestalt.xpc com.apple.lsd
    com.apple.powerd com.apple.logd_helper
    com.apple.iconservices.iconservicesagent com.apple.pluginkit.pkd
    com.apple.SpringBoard com.apple.wifid
""".split()
mkjobs_py = os.path.join(USERLAND_DIR, "mkjobs.py")
cmd = [sys.executable, mkjobs_py, "--rest", "--root-volume", ROOT_VOLUME_LISTING,
       JOBSRC, os.path.join(ROOT_DIR, "LaunchDaemons")] + ios_jobs
env = dict(os.environ)
env.setdefault("OSLOG", "com.apple.backboardd")
print("Running mkjobs.py...")
res = subprocess.run(cmd, capture_output=True, text=True, env=env)
print(res.stdout)
if res.returncode != 0 or res.stderr:
    print("mkjobs stderr:", res.stderr)
if res.returncode != 0:
    sys.exit("FAILED: mkjobs.py")

# 7. var.skel
var_skel = os.path.join(IOS_DIR, "var.skel")
if os.path.isfile(var_skel):
    shutil.copy2(var_skel, os.path.join(ROOT_DIR, "etc", "var.skel"))
    # time zones, as userland/build.sh does them: the template's links go in a circle until the time zone
    # daemon has run (/usr/share/zoneinfo points back into /var); point them at the data that ships with the
    # system, and use WILLOW_TZ's zone (default Europe/Warsaw) instead of Cupertino's
    zone = os.environ.get("WILLOW_TZ", "Europe/Warsaw")
    skel_path = os.path.join(ROOT_DIR, "etc", "var.skel")
    with open(skel_path, encoding="utf-8", newline="\n") as f:
        skel = f.read().split("\n")
    for i, line in enumerate(skel):
        fields = line.split("\t")
        if fields == ["l", "/usr/share/zoneinfo", "/private/var/db/timezone/zoneinfo"]:
            skel[i] = "l\t/usr/share/zoneinfo.default\t/private/var/db/timezone/zoneinfo"
        elif len(fields) == 3 and fields[0] == "l" and fields[2] == "/private/var/db/timezone/localtime":
            skel[i] = f"l\t/var/db/timezone/zoneinfo/{zone}\t/private/var/db/timezone/localtime"
    with open(skel_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(skel))
    # append local var entries
    var_dir = os.path.join(USERLAND_DIR, "var")
    with open(os.path.join(ROOT_DIR, "etc", "var.skel"), "a", encoding="utf-8", newline="\n") as out:
        for r, ds, fs in os.walk(var_dir):
            rel = os.path.relpath(r, var_dir).replace("\\", "/")
            for f in fs:
                full_rel = (rel + "/" + f) if rel != "." else f
                owner = "501" if full_rel.startswith("mobile/") else "0"
                out.write(f"f\t644\t{owner}\t{owner}\t/private/var/{full_rel}\t/var/{full_rel}\n")
        out.write("d\t700\t501\t501\t/private/var/mobile/tmp\n")

# Copy var folder to root/var
if os.path.isdir(os.path.join(USERLAND_DIR, "var")):
    shutil.copytree(os.path.join(USERLAND_DIR, "var"), os.path.join(ROOT_DIR, "var"), dirs_exist_ok=True)

# 7b. xpc without launchd.plist (launchd would read Apple's list of all jobs instead of LaunchDaemons),
# and the audio server's plug-in directory with only our device in it (as userland/build.sh does)
for f in ["extensions.plist", "extensions.plist.sig"]:
    src = os.path.join(IOS_DIR, "rootfs", "System", "Library", "xpc", f)
    if os.path.isfile(src):
        shutil.copy2(src, os.path.join(ROOT_DIR, "xpc", f))

# 7c. the touch screen's firmware (bsd/dev/redwood_novatek.c loads fw/novatek_ts_fw.bin into the chip):
# the phone's own file, put in ../fw-touch by hand -- willow's Shenchao panel runs novatek_ts_ebbg_fw.bin
# (version 8, what the chip reports under Android), not the Tianma one (version 17)
fw_touch = os.path.join(BASE_DIR, "fw-touch", "novatek_ts_fw.bin")
if os.path.isfile(fw_touch):
    os.makedirs(os.path.join(ROOT_DIR, "fw"), exist_ok=True)
    shutil.copy2(fw_touch, os.path.join(ROOT_DIR, "fw", "novatek_ts_fw.bin"))
    print("touch firmware: fw/novatek_ts_fw.bin")
else:
    print("touch firmware: none in fw-touch/ (no touch on willow)")

# 7d. the GPU's (bsd/dev/redwood_a610.c, a610_zap=1): its zap shader and the command processor's
# microcode, the phone's own /vendor/firmware/a610_zap.{mdt,b00..b02} and a630_sqe.fw, in ../fw-a610
fw_gpu_dir = os.path.join(BASE_DIR, "fw-a610")
gpu_files = ["a610_zap.mdt", "a610_zap.b00", "a610_zap.b01", "a610_zap.b02", "a630_sqe.fw"]
if all(os.path.isfile(os.path.join(fw_gpu_dir, f)) for f in gpu_files):
    os.makedirs(os.path.join(ROOT_DIR, "fw"), exist_ok=True)
    for f in gpu_files:
        shutil.copy2(os.path.join(fw_gpu_dir, f), os.path.join(ROOT_DIR, "fw", f))
    print("GPU firmware: fw/" + ", fw/".join(gpu_files))
else:
    print("GPU firmware: not all of it in fw-a610/ (the system draws in software)")

# 7d2. willow's cameras: the sensors' registers (bsd/dev/willow_camstream.h), made by willow-hackios/tools/willow-camtable.py
# out of Linux's driver, in ../fw-camera (not in the repository)
for name in ["camera-ov8856.tab"]:
    src = os.path.join(BASE_DIR, "fw-camera", name)
    if os.path.isfile(src):
        os.makedirs(os.path.join(ROOT_DIR, "fw"), exist_ok=True)
        shutil.copy2(src, os.path.join(ROOT_DIR, "fw", name))
        print("camera: fw/" + name)
    else:
        print("camera: no " + name + " in fw-camera/ (no pictures)")

# 7e. OpenGL ES for the window server (src/inject.c, opengl_es(): loaded only where the kernel kept
# the GPU, service RedwoodGPU): Mesa's freedreno (tools/mk-mesa.sh) and the bridge to it (src/eagl.c,
# src/gl_osmesa.c), both built on the build host, in ../gl-willow. GL=0 in the environment leaves them out.
gl_dir = os.path.join(BASE_DIR, "gl-willow")
gl_files = ["libOSMesa.8.dylib", "libredwood-gl.dylib"]
if os.environ.get("GL", "1") != "0" and all(os.path.isfile(os.path.join(gl_dir, f)) for f in gl_files):
    for f in gl_files:
        shutil.copy2(os.path.join(gl_dir, f), os.path.join(ROOT_DIR, "lib", f))
    print("OpenGL ES: lib/" + ", lib/".join(gl_files))
else:
    print("OpenGL ES: none (GL=0, or not in gl-willow/)")


# willow: the audio server's plug-in (userland/src/audio_plugin.c, built on the build host into
# ../audio-willow/RedwoodAudio): its "Actuator" output is how iOS's haptics reach the kernel's
# vibrator (/dev/redwood-haptic), its "Speaker" output what /dev/redwood-audio counts. In lib/ as a
# bundle; the link in hal/ (below), which init binds on /System/Library/Audio/Plug-Ins/HAL, makes
# mediaserverd load it. AUDIO=0 in the environment leaves it out.
audio_bin = os.path.join(BASE_DIR, "audio-willow", "RedwoodAudio")
if os.environ.get("AUDIO", "1") != "0" and os.path.isfile(audio_bin):
    bundle = os.path.join(ROOT_DIR, "lib", "RedwoodAudio.driver")
    os.makedirs(bundle, exist_ok=True)
    shutil.copy2(audio_bin, os.path.join(bundle, "RedwoodAudio"))
    shutil.copy2(os.path.join(USERLAND_DIR, "src", "audio_plugin.plist"), os.path.join(bundle, "Info.plist"))
    print("audio: lib/RedwoodAudio.driver")

# 7c. Wallpapers for boot-arg fbscale=2 (375 x 812 points at scale 2): iOS has them for the screen class
# 375w-812h@3x~iphone alone, and at scale 2 the home and lock screens are black. A twin of each, named
# @2x, with the class in its Wallpaper.plist at 2x and links to the original's animations; init.c
# (willow_wallpapers_2x) puts willow-wallpaper/COLLECTION over the collection's Wallpapers as a union mount.
WP_DIR = os.path.join(IOS_DIR, "rootfs", "Library", "Wallpaper", "Collections")
shutil.rmtree(os.path.join(ROOT_DIR, "wallpaper"), ignore_errors=True)   # the first name of it
wp_out = os.path.join(ROOT_DIR, "willow-wallpaper")
shutil.rmtree(wp_out, ignore_errors=True)
wp_links = []
if os.path.isdir(WP_DIR):
    for coll in sorted(os.listdir(WP_DIR)):
        wdir = os.path.join(WP_DIR, coll, "Wallpapers")
        if not os.path.isdir(wdir):
            continue
        for b3 in sorted(os.listdir(wdir)):
            if not b3.endswith("-375w-812h@3x~iphone.wallpaper"):
                continue
            with open(os.path.join(wdir, b3, "Wallpaper.plist"), "rb") as f:
                wp = plistlib.load(f)
            if wp.get("logicalScreenClass") != "375w-812h@3x~iphone":
                continue
            wp["logicalScreenClass"] = "375w-812h@2x~iphone"
            b2 = b3[: -len("@3x~iphone.wallpaper")] + "@2x~iphone.wallpaper"
            os.makedirs(os.path.join(wp_out, coll, b2))
            with open(os.path.join(wp_out, coll, b2, "Wallpaper.plist"), "wb") as f:
                plistlib.dump(wp, f, fmt=plistlib.FMT_BINARY)
            for item in sorted(os.listdir(os.path.join(wdir, b3))):
                if item != "Wallpaper.plist":
                    wp_links.append(f"120755\t0\t0\twillow-wallpaper/{coll}/{b2}/{item}\t"
                                    f"/Library/Wallpaper/Collections/{coll}/Wallpapers/{b3}/{item}\n")
    print(f"wallpapers at scale 2: {len(os.listdir(wp_out)) if os.path.isdir(wp_out) else 0} collections, "
          f"{len(wp_links)} links")
else:
    print("wallpapers at scale 2: none (no ios165/rootfs)")

# 8. Build root.apfs
# NTFS gives every file 100666 and every directory 040777; XNU's exec_check_permissions then refuses
# /redwood/sbin/init with EACCES. The manifest gives every path the mode a Unix build would.
sys.path.insert(0, os.path.join(BASE_DIR, "tools", "apfs"))
import manifest_util

def root_mode(rel, full):
    top = rel.split("/", 1)[0]
    if top in ("sbin", "bin") or (top == "lib" and rel.endswith(".dylib")):
        return (0o100755, 0, 0)
    return None  # 100755 for any other Mach-O / script, 100644 otherwise

root_lines = manifest_util.tree_lines(ROOT_DIR, file_mode=root_mode)
root_lines += wp_links
if os.path.isdir(os.path.join(ROOT_DIR, "lib", "RedwoodAudio.driver")):
    root_lines.append("120755\t0\t0\thal/RedwoodAudio.driver\t/redwood/lib/RedwoodAudio.driver\n")
# (no "redwood -> ." link: this image is md1, which stage0 on flashboot.apfs mounts on /redwood)

out_apfs = os.path.join(USERLAND_DIR, "root.apfs")
manifest_root = os.path.join(USERLAND_DIR, "root.manifest")
with open(manifest_root, "w", encoding="utf-8", newline="\n") as mf:
    mf.writelines(root_lines)
print(f"root.manifest: {len(root_lines)} entries, "
      f"{sum(1 for l in root_lines if l.startswith('100755'))} with mode 100755")

cmd_mkapfs = [sys.executable, MKAPFS, "-z", "--plain", "fw", "-o", out_apfs, f"redwood={ROOT_DIR},manifest={manifest_root}"]
print("Creating root.apfs...")
res = subprocess.run(cmd_mkapfs, capture_output=True, text=True)
print(res.stdout)
if res.stderr:
    print("mkapfs stderr:", res.stderr)

if os.path.isfile(out_apfs):
    size_mb = os.path.getsize(out_apfs) / (1024 * 1024)
    print(f"SUCCESS: root.apfs created ({size_mb:.2f} MB)")
else:
    sys.exit("FAILED: root.apfs was not created!")

# 9. flashboot.apfs: the boot volume, the root the kernel starts from (resident image = md0).
# stage0 as /sbin/launchd mounts root.apfs (md1) on /redwood and runs /redwood/sbin/init, which with
# root_apfs=ufs_system mounts the iOS volume on /flash and makes it the root. The cryptexes come from
# the flash (containers 1 and 2 of system.apfs), so this is the boot volume alone (CRYPTEXES=flash).
FLASHBOOT_DIR = os.path.join(USERLAND_DIR, "flashboot")
if os.path.exists(FLASHBOOT_DIR):
    shutil.rmtree(FLASHBOOT_DIR)
# jb: where init mounts the package manager's prefix from the flash (container 3, tools/mk-jb.sh);
# jb-rw: its writable copy; jb-bin: the programs Sileo runs from /bin, links into the prefix (init.c)
fb_dirs = ["sbin", "redwood", "dev", "flash", "Cryptexes/OS", "Cryptexes/App", "jb", "jb-rw", "jb-bin"]
for d in fb_dirs:
    os.makedirs(os.path.join(FLASHBOOT_DIR, d), exist_ok=True)
stage0_src = os.path.join(PREBUILT_DIR, "stage0")
if not os.path.isfile(stage0_src):
    sys.exit("FAILED: prebuilt/userland/stage0 is missing")
shutil.copy2(stage0_src, os.path.join(FLASHBOOT_DIR, "sbin", "launchd"))

fb_lines = ["40755\t0\t0\tCryptexes\n"] + [f"40755\t0\t0\t{d}\n" for d in fb_dirs]
fb_lines.append("100755\t0\t0\tsbin/launchd\n")
for c in ["chmod", "cp", "mkdir", "mv", "rm"]:   # userland/build.sh, SILEO_BIN
    fb_lines.append(f"120755\t0\t0\tjb-bin/{c}\t/var/jb/usr/bin/{c}\n")
manifest_fb = os.path.join(USERLAND_DIR, "flashboot.manifest")
with open(manifest_fb, "w", encoding="utf-8", newline="\n") as mf:
    mf.writelines(fb_lines)

out_fb = os.path.join(USERLAND_DIR, "flashboot.apfs")
if os.path.exists(out_fb):
    os.remove(out_fb)
cmd_fb = [sys.executable, MKAPFS, "-z", "-o", out_fb, f"Boot={FLASHBOOT_DIR},manifest={manifest_fb}"]
print("Creating flashboot.apfs...")
res = subprocess.run(cmd_fb, capture_output=True, text=True)
print(res.stdout)
if res.stderr:
    print("mkapfs stderr:", res.stderr)
if not os.path.isfile(out_fb):
    sys.exit("FAILED: flashboot.apfs was not created!")
print(f"SUCCESS: flashboot.apfs created ({os.path.getsize(out_fb) / (1024 * 1024):.2f} MB)")
