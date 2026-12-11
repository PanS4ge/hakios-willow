#!/usr/bin/env python3
"""Turn an arm64 Mach-O that ld64.lld linked as a dynamic executable into a static one.

usage: macho_static.py IN OUT

ld64.lld has no -static: it always writes LC_LOAD_DYLINKER + LC_MAIN and marks the file PIE. Our
freestanding programs (init, stage0, child, var_store: libmini, no libraries) start before there is
a dyld, so the kernel has to run them itself: this drops LC_LOAD_DYLINKER, LC_MAIN and
LC_ENCRYPTION_INFO_64, adds an LC_UNIXTHREAD whose pc is the entry point, and clears every header
flag but MH_NOUNDEFS -- without MH_PIE the kernel maps the file at its link address, so the absolute
pointers the linker wrote into __DATA are right and no rebasing is needed. Link with
-Wl,-no_fixup_chains (plain pointers, not chained fixups) and -Wl,-headerpad,0x400 (room for the
288-byte LC_UNIXTHREAD).
"""
import struct
import sys

LC_SEGMENT_64 = 0x19
LC_UNIXTHREAD = 0x5
LC_LOAD_DYLINKER = 0xE
LC_MAIN = 0x80000028
LC_ENCRYPTION_INFO_64 = 0x2C
LC_DYLD_CHAINED_FIXUPS = 0x80000034
MH_NOUNDEFS = 0x1
ARM_THREAD_STATE64, ARM_THREAD_STATE64_COUNT = 6, 68


def main(src, dst):
    d = bytearray(open(src, 'rb').read())
    magic, cpu, sub, ftype, ncmds, sizeofcmds, flags, _ = struct.unpack_from('<IiiIIIII', d, 0)
    if magic != 0xFEEDFACF or ftype != 2:
        sys.exit(f'{src}: not a 64-bit Mach-O executable')
    off, kept, entryoff, text_vm, text_fileoff, first_data = 32, [], None, None, None, None
    for _ in range(ncmds):
        cmd, csz = struct.unpack_from('<II', d, off)
        body = bytes(d[off:off + csz])
        if cmd == LC_MAIN:
            entryoff = struct.unpack_from('<Q', body, 8)[0]
        elif cmd == LC_DYLD_CHAINED_FIXUPS:
            sys.exit(f'{src}: has chained fixups; link with -Wl,-no_fixup_chains')
        elif cmd not in (LC_LOAD_DYLINKER, LC_ENCRYPTION_INFO_64):
            kept.append(body)
        if cmd == LC_SEGMENT_64:
            seg = body[8:24].rstrip(b'\0')
            vmaddr, vmsize, fileoff, filesize = struct.unpack_from('<QQQQ', body, 24)
            nsects = struct.unpack_from('<I', body, 64)[0]
            if seg == b'__TEXT':
                text_vm, text_fileoff = vmaddr, fileoff
            for i in range(nsects):
                s = 72 + i * 80
                sect_off = struct.unpack_from('<I', body, s + 48)[0]
                if sect_off and (first_data is None or sect_off < first_data):
                    first_data = sect_off
        off += csz
    if entryoff is None or text_vm is None:
        sys.exit(f'{src}: no LC_MAIN or no __TEXT')
    pc = text_vm + entryoff - text_fileoff
    state = [0] * ARM_THREAD_STATE64_COUNT
    # x0..x28 (29*2 words), fp, lr, sp, pc, cpsr, pad: pc is words 64..65
    state[64], state[65] = pc & 0xFFFFFFFF, pc >> 32
    thread = struct.pack('<IIII', LC_UNIXTHREAD, 16 + 4 * ARM_THREAD_STATE64_COUNT, ARM_THREAD_STATE64,
                         ARM_THREAD_STATE64_COUNT) + struct.pack(f'<{ARM_THREAD_STATE64_COUNT}I', *state)
    cmds = b''.join(kept) + thread
    if 32 + len(cmds) > first_data:
        sys.exit(f'{src}: no room for LC_UNIXTHREAD; link with -Wl,-headerpad,0x400')
    d[32:32 + sizeofcmds] = b'\0' * sizeofcmds
    d[32:32 + len(cmds)] = cmds
    struct.pack_into('<IIII', d, 16, len(kept) + 1, len(cmds), MH_NOUNDEFS, 0)
    open(dst, 'wb').write(d)
    print(f'{dst}: static, entry {pc:#x}, {len(kept) + 1} load commands')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
