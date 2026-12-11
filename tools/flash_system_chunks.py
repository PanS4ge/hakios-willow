import os
import sys
import hashlib
import subprocess
import time

SYSTEM_APFS = r"C:\Users\patry\Desktop\willow-hackios-userland\userland\system.apfs"
CHUNK_TMP = r"C:\Users\patry\Desktop\willow-hackios\out\chunk.bin"
SERIAL = "1644bc77"

if not os.path.isfile(SYSTEM_APFS):
    sys.exit(f"File not found: {SYSTEM_APFS}")

total_size = os.path.getsize(SYSTEM_APFS)
chunk_bytes = 400 * 1024 * 1024  # 400 MiB = 100 * 4 MiB blocks
block_size = 4 * 1024 * 1024     # 4 MiB
blocks_per_chunk = chunk_bytes // block_size # 100

print(f"=== FLASHING SYSTEM.APFS TO {SERIAL} ===")
print(f"Total size: {total_size} bytes ({total_size / (1024*1024):.2f} MB)")
print(f"Chunk size: {chunk_bytes} bytes ({chunk_bytes / (1024*1024):.2f} MB)")

start_time = time.time()
offset = 0
chunk_idx = 0

with open(SYSTEM_APFS, "rb") as f_in:
    while offset < total_size:
        this_chunk_size = min(chunk_bytes, total_size - offset)
        seek_blocks = (offset // block_size)
        print(f"\n[Chunk {chunk_idx + 1}] Offset {offset} ({offset/(1024*1024):.1f} MB), seek={seek_blocks} (blocks of 4M), size={this_chunk_size/(1024*1024):.2f} MB...")
        
        chunk_data = f_in.read(this_chunk_size)
        with open(CHUNK_TMP, "wb") as f_chunk:
            f_chunk.write(chunk_data)
        
        # 1. Push chunk to /tmp/chunk.bin
        push_cmd = ["adb", "-s", SERIAL, "push", CHUNK_TMP, "/tmp/chunk.bin"]
        subprocess.check_call(push_cmd)
        
        # 2. dd into /dev/block/by-name/system with conv=notrunc and seek
        dd_cmd = [
            "adb", "-s", SERIAL, "shell",
            f"dd if=/tmp/chunk.bin of=/dev/block/by-name/system bs=4M seek={seek_blocks} conv=notrunc && rm /tmp/chunk.bin"
        ]
        res = subprocess.check_output(dd_cmd).decode()
        print(f"  dd output: {res.strip()}")
        
        offset += this_chunk_size
        chunk_idx += 1

if os.path.isfile(CHUNK_TMP):
    os.unlink(CHUNK_TMP)

elapsed = time.time() - start_time
print(f"\n=== FLASH COMPLETED IN {elapsed:.1f} SECONDS ===")

# Zero out logdump partition
print("\nZeroing logdump partition...")
subprocess.check_call(["adb", "-s", SERIAL, "shell", "dd if=/dev/zero of=/dev/block/by-name/logdump bs=1M count=4 2>/dev/null; sync"])
print("logdump reset done.")
