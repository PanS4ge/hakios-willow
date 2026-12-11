#!/usr/bin/env python3
"""fdtdump.py DTB [FILTER]: every device tree in DTB (concatenated ones too) as text, like dtc -O dts, roughly.
With FILTER, only the nodes whose path or properties contain it (and their properties)."""
import struct
import sys


def show(value):
    if value and value[-1:] == b"\0" and all(32 <= c < 127 or c == 0 for c in value) and b"\0\0" not in value:
        return " = " + ", ".join('"%s"' % s for s in value[:-1].decode().split("\0"))
    if not value:
        return ""
    if len(value) % 4 == 0:
        return " = <" + " ".join("%#x" % v for v in struct.unpack(">%dI" % (len(value) // 4), value)) + ">"
    return " = [" + " ".join("%02x" % c for c in value) + "]"


def dump(blob, base, flt):
    magic, total, off_struct, off_strings = struct.unpack_from(">IIII", blob, base)
    if magic != 0xd00dfeed:
        return 0
    strings = base + off_strings
    at = base + off_struct
    path, nodes, current = [], [], None
    while True:
        token = struct.unpack_from(">I", blob, at)[0]
        at += 4
        if token == 1:
            end = blob.index(b"\0", at)
            path.append(blob[at:end].decode(errors="replace"))
            at = (end + 4) & ~3
            current = ["/".join(path) or "/", []]
            nodes.append(current)
        elif token == 2:
            path.pop()
        elif token == 3:
            size, name_off = struct.unpack_from(">II", blob, at)
            at += 8
            value = blob[at:at + size]
            at = (at + size + 3) & ~3
            name = blob[strings + name_off:blob.index(b"\0", strings + name_off)].decode()
            nodes[-1][1].append(name + show(value))
        elif token == 4:
            continue
        elif token == 9:
            break
    for node_path, props in nodes:
        if flt and flt not in node_path and not any(flt in p for p in props):
            continue
        print(node_path)
        for p in props:
            print("    " + p)
    return total


def main():
    blob = open(sys.argv[1], "rb").read()
    flt = sys.argv[2] if len(sys.argv) > 2 else None
    at = 0
    n = 0
    while at + 4 <= len(blob):
        at = blob.find(b"\xd0\x0d\xfe\xed", at)
        if at < 0:
            break
        print("==== device tree %d at %#x" % (n, at))
        total = dump(blob, at, flt)
        n += 1
        at += max(total, 4)


if __name__ == "__main__":
    main()
