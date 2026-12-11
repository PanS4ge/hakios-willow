import gzip
import os
import subprocess
import sys

BASE = os.path.dirname(os.path.abspath(__file__))
PREBUILT = os.path.join(BASE, "prebuilt", "uefi")
OUT_DIR = os.path.join(BASE, "out")

SHIM = os.path.join(PREBUILT, "BootShim_willow.bin")
FD = os.path.join(PREBUILT, "SILICIUM_UEFI_willow.fd")
PAYLOAD = os.path.join(OUT_DIR, "willow-ios-payload.bin")
DTB = os.path.join(PREBUILT, "willow_stock_trinket.dtb")
MKBOOTIMG = os.path.join(PREBUILT, "mkbootimg.py")
RAMDISK_EMPTY = os.path.join(PREBUILT, "ramdisk")
OUT_IMG = os.path.join(OUT_DIR, "willow-ios-trinket.img")

print("=== BUILDING WILLOW TRINKET IOS BOOT IMAGE ===")

shim_data = open(SHIM, "rb").read()
fd_data = open(FD, "rb").read()
payload_data = open(PAYLOAD, "rb").read()
dtb_data = open(DTB, "rb").read()

print(f"Shim: {len(shim_data)} bytes")
print(f"UEFI FD: {len(fd_data)} bytes")
print(f"Payload: {len(payload_data)} bytes")
print(f"DTB (Trinket): {len(dtb_data)} bytes")

# Build blob: BootShim + UEFI FD + XNUP Payload
blob = shim_data + fd_data + payload_data
blob += b'\0' * (-len(blob) % 16)
print(f"Total uncompressed blob: {len(blob)} bytes")

kernel_gz = os.path.join(OUT_DIR, "kernel_trinket.gz")
with open(kernel_gz, "wb") as f:
    f.write(gzip.compress(blob, 6))

print(f"Compressed kernel (gzip): {os.path.getsize(kernel_gz)} bytes")

# Pack with mkbootimg v2
cmd = [
    sys.executable, MKBOOTIMG,
    "--header_version", "2",
    "--pagesize", "4096",
    "--base", "0x0",
    "--kernel_offset", "0x8000",
    # above the kernel's decompressed image: at 0x1000000 / 0x1f00000 ABL wrote the (empty) ramdisk
    # and the DTB over the __LINKEDIT of mach.development.bcm2837 (docs/research_run28_sigkill_and_payload.md)
    "--ramdisk_offset", "0x2200000",
    "--tags_offset", "0x100",
    "--dtb_offset", "0x2400000",
    "--kernel", kernel_gz,
    "--ramdisk", RAMDISK_EMPTY,
    "--dtb", DTB,
    "-o", OUT_IMG
]

subprocess.check_call(cmd)
os.unlink(kernel_gz)

print(f"SUCCESS! Created {OUT_IMG}: {os.path.getsize(OUT_IMG)} bytes ({os.path.getsize(OUT_IMG)/(1024*1024):.2f} MB)")
