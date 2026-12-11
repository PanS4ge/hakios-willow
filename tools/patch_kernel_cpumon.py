#!/usr/bin/env python3
"""Let any process turn its CPU usage monitor off: patch_kernel_cpumon.py KERNEL [OUT]

In proc_set_task_ruse_cpu (osfmk/kern/task_policy.c) a request with TASK_POLICY_CPUMON_DISABLE
(percentage 0xff) disables the monitor only when the caller has
com.apple.private.kernel.override-cpumon; otherwise the kernel prints "process %s[%d] denied attempt
to escape CPU monitor (missing required entitlement)" and re-arms it with the defaults. This kernel
checks no code signatures, so no process has that entitlement: lsd asks again and again on the
first boot while it builds its database, floods the console and is then caught "burning CPU"
(spindump) by the very monitor it asked to drop. The test is one `cbz w26, <not entitled>`; this
turns it into a NOP, so the disable path is always taken. The instruction is found by its place
right after the `cmp w8, #0xff; b.eq` that leads to it and checked before anything is written.
"""
import struct
import sys

NOP = 0xD503201F


def main(src, dst):
    d = bytearray(open(src, 'rb').read())
    hits = []
    # b.eq at P (cmp w8,#0xff before it) whose target is a `cbz w26, X`
    for off in range(0, len(d) - 8, 4):
        cmp, beq = struct.unpack_from('<II', d, off)
        if cmp != 0x7103FD1F:                            # cmp w8, #0xff
            continue
        if (beq & 0xFF00001F) != 0x54000000:             # b.eq imm19
            continue
        imm = (beq >> 5) & 0x7FFFF
        if imm & 0x40000:
            imm -= 0x80000
        target = off + 4 + imm * 4
        if not 0 <= target < len(d) - 4:
            continue
        ins = struct.unpack_from('<I', d, target)[0]
        if (ins & 0xFF00001F) == 0x3400001A:             # cbz w26, ...
            hits.append(target)
    hits = sorted(set(hits))
    if len(hits) != 1:
        sys.exit(f'{src}: expected one cpumon entitlement test, found {len(hits)} '
                 '(already patched, or a different kernel)')
    struct.pack_into('<I', d, hits[0], NOP)
    open(dst, 'wb').write(d)
    print(f'{dst}: cbz w26 at file offset {hits[0]:#x} -> nop (CPU monitor can be disabled without the entitlement)')


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[-1])
