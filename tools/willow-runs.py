#!/usr/bin/env python3
"""The logs in an image of willow's logdump partition (xnuloader/loader.c, log_keep_last), as files.

    willow-runs.py out/logdump.bin                          list them
    willow-runs.py out/logdump.bin --last FILE              the last run's (the partition's beginning) into FILE
    willow-runs.py out/logdump.bin --kept DIR               the ones kept of the runs before, DIR/kept-NNNN-CRC.txt;
                                                            a file that is there already is left alone

The image: adb exec-out "dd if=/dev/block/by-name/logdump bs=1M count=64" in OrangeFox.
"""
import argparse
import os
import struct
import zlib

PLACE, BLOCK, MAGIC = 2 << 20, 4096, b"WILLORUN"
a = argparse.ArgumentParser()
a.add_argument("image")
a.add_argument("--last")
a.add_argument("--kept")
a = a.parse_args()
with open(a.image, "rb") as f:
    image = f.read()

last = image[:PLACE].rstrip(b"\0")
end = last.rfind(b"== END OF LOG ==\n")
last = (last if end < 0 else last[:end + 17]).replace(b"\0", b"")
print(f"last run: {len(last)} bytes" + (f" -> {a.last}" if a.last else ""))
if a.last:
    with open(a.last, "wb") as f:
        f.write(last)

kept = []
for at in range(PLACE, len(image) - BLOCK, PLACE):
    magic, version, size, number, length, crc, loader_only = struct.unpack_from("<8s6I", image, at)
    if magic == MAGIC and 0 < length <= PLACE - BLOCK:
        text = image[at + BLOCK:at + BLOCK + length]
        kept.append((number, length, crc, loader_only, text))
for number, length, crc, loader_only, text in sorted(kept):
    what = "no kernel ran" if loader_only else "PANIC" if b"panic(" in text else ""
    state = "" if zlib.crc32(text) == crc else "DOES NOT READ BACK"
    path = os.path.join(a.kept, f"kept-{number:04}-{crc:08x}.txt") if a.kept else None
    new = path is not None and not os.path.exists(path) and not state
    if new:
        os.makedirs(a.kept, exist_ok=True)
        with open(path, "wb") as f:
            f.write(text)
    if path is None or new or state:
        print(f"run {number}: {length} bytes {what} {state}" + (f" -> {path}" if new else ""))
print(f"{len(kept)} kept")
