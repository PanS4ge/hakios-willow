#!/usr/bin/env python3
"""fetch.sh's unpacking, on Windows: lay out iOS 16.5 (20F66) from the three disk images.

usage: unpack-windows.py [rootfs] [cryptex] [app] [jobs]     (default: all four)

Needs rootfs.dmg, cryptex-os.dmg and cryptex-app.dmg here (fetch-from-ipsw.py), 7-Zip 23+ and
../tools/unzbm (7-Zip leaves every LZBITMAP file empty, its data in NTFS streams; its zbm.dll is
made by ../tools/unzbm/build.sh, once). What a step
replaces is first renamed to NAME.old (the 16.7.16 copy the image was made of before), never
deleted. Unlike fetch.sh this also moves the applications iOS keeps in
private/var/staged_system_apps into Applications (userland/build.sh does it on Linux, and
system.manifest names them there) and copies rootfs/sbin/launchd to ./launchd (what
build_flash_system.py installs as launchd.ios).
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SEVENZIP = r"C:\Program Files\7-Zip\7z.exe"
UNZBM = os.path.join(HERE, "..", "tools", "unzbm", "unzbm.py")
FONT_TRIM = os.path.join(HERE, "..", "tools", "font_trim.py")
CACHE = "20F66__iPhone10,3_6"


def p(*parts):
    return os.path.join(HERE, *parts)


def lp(path):
    path = os.path.abspath(path)
    return path if path.startswith("\\\\?\\") else "\\\\?\\" + path


def set_aside(name):
    """Rename HERE/name to name.old (dropping an older name.old) so the step starts clean."""
    if not os.path.exists(p(name)):
        return
    if os.path.exists(p(name + ".old")):
        shutil.rmtree(lp(p(name + ".old")))
    os.rename(p(name), p(name + ".old"))
    print(f"  {name} -> {name}.old")


def sevenzip(args, log):
    with open(p(log), "wb") as out:
        rc = subprocess.run([SEVENZIP] + args, stdout=out, stderr=subprocess.STDOUT).returncode
    print(f"  7z {args[0]}: exit {rc} (log {log}; 2 is expected: LZBITMAP)")


def unzbm(directory):
    subprocess.run([sys.executable, UNZBM, directory], check=True)


def run(cmd, **kw):
    print("  $", " ".join(os.path.basename(c) if i < 2 else c for i, c in enumerate(cmd)))
    subprocess.run(cmd, check=True, **kw)


def rootfs():
    print("rootfs:")
    listing = subprocess.run([SEVENZIP, "l", "-slt", "-sccUTF-8", p("rootfs.dmg")], capture_output=True,
                             check=True).stdout.replace(b"\r\n", b"\n")
    # 7-Zip on Windows writes paths with backslashes; select-system.py matches them with slashes
    listing = b"\n".join(l.replace(b"\\", b"/") if l.startswith(b"Path = ") else l for l in listing.split(b"\n"))
    with open(p("rootfs.slt"), "wb") as out:
        out.write(listing)
    env = dict(os.environ, PYTHONUTF8="1")  # the listing is UTF-8, not the ANSI code page
    run([sys.executable, p("select-system.py"), p("rootfs.slt"), p("system.files"), p("system.manifest")], env=env)
    with open(p("var.skel"), "wb") as out:
        run([sys.executable, p("mkvarskel.py"), p("rootfs.slt")], stdout=out, env=env)
    # text mode wrote CRLF: the manifests are LF (mkapfs.py), the 7-Zip list file backslashes
    for name in ("system.manifest", "var.skel"):
        with open(p(name), "rb") as f:
            data = f.read().replace(b"\r\n", b"\n")
        with open(p(name), "wb") as f:
            f.write(data)
    with open(p("system.files"), "rb") as f:
        data = f.read().replace(b"\r\n", b"\n").replace(b"/", b"\\")
    with open(p("system.files"), "wb") as f:
        f.write(data)
    with open(p("system.files"), "rb") as f:
        print(f"  extracting {sum(1 for _ in f)} files")
    set_aside("rootfs")
    sevenzip(["x", "-y", "-scsUTF-8", "-o" + p("rootfs"), p("rootfs.dmg"), "@" + p("system.files")], "extract-system.log")
    unzbm(p("rootfs"))
    run([sys.executable, FONT_TRIM, "emoji", p("rootfs/System/Library/Fonts/CoreAddition/AppleColorEmoji-160px.ttc"),
         p("rootfs/System/Library/Fonts/CoreAddition/AppleColorEmoji-160px.ttc"), "40,64,96"])
    run([sys.executable, FONT_TRIM, "faces", p("rootfs/System/Library/Fonts/LanguageSupport/PingFang.ttc"),
         p("rootfs/System/Library/Fonts/LanguageSupport/PingFang.ttc"), r"^\.?PingFang(SC|TC|HK)-(Regular|Semibold)$"])
    staged = p("rootfs", "private", "var", "staged_system_apps")
    if os.path.isdir(staged):
        apps = os.listdir(staged)
        for app in apps:
            dst = p("rootfs", "Applications", app)
            if os.path.exists(dst):
                shutil.rmtree(lp(dst))
            os.rename(os.path.join(staged, app), dst)
        shutil.rmtree(lp(p("rootfs", "private", "var")))
        print(f"  {len(apps)} staged applications moved into Applications")
    shutil.copy2(p("rootfs", "sbin", "launchd"), p("launchd"))
    print("  rootfs/sbin/launchd -> launchd")


def cryptex():
    print("OS cryptex:")
    set_aside("cryptex")
    sevenzip(["x", "-y", "-o" + p("cryptex"), p("cryptex-os.dmg"), "-xr!com.apple.dyld", r"-x!System\DriverKit"],
             "extract-cryptex.log")
    unzbm(p("cryptex"))
    set_aside(CACHE)
    if os.path.exists(p("cryptex.cache")):
        shutil.rmtree(lp(p("cryptex.cache")))
    sevenzip(["x", "-y", "-o" + p("cryptex.cache"), p("cryptex-os.dmg"), r"System\Library\Caches\com.apple.dyld",
              "-xr!*.symbols*"], "extract-dyld.log")
    unzbm(p("cryptex.cache"))
    os.rename(p("cryptex.cache", "System", "Library", "Caches", "com.apple.dyld"), p(CACHE))
    shutil.rmtree(lp(p("cryptex.cache")))
    n = len(os.listdir(p(CACHE)))
    print(f"  {CACHE}: {n} files")
    if n != 43:
        sys.exit("unpack-windows.py: the dyld shared cache is incomplete")


def app():
    print("App cryptex:")
    set_aside("cryptex-app")
    sevenzip(["x", "-y", "-o" + p("cryptex-app"), p("cryptex-app.dmg")], "extract-cryptex-app.log")
    unzbm(p("cryptex-app"))
    if not os.path.isfile(p("cryptex-app", "usr", "libexec", "webbookmarksd")):
        sys.exit("unpack-windows.py: the App cryptex is incomplete")


def jobs():
    print("launchd jobs:")
    run([sys.executable, p("extract-jobs.py"), p("rootfs.dmg")])


STEPS = {"rootfs": rootfs, "cryptex": cryptex, "app": app, "jobs": jobs}

if __name__ == "__main__":
    for step in sys.argv[1:] or list(STEPS):
        STEPS[step]()
    print("unpack-windows.py: done")
