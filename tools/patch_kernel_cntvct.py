#!/usr/bin/env python3
"""Read the counter the way an erratum-858921 core needs it: patch_kernel_cntvct.py KERNEL [OUT]

willow's Gold cluster (Kryo 260 Gold) is a Cortex-A73, and an A73 can read CNTVCT_EL0 wrong while its
low 32 bits roll over (ARM erratum 858921): the high half already one up, the low one not yet down.
Run 41 died of it 895 s in, as the counter went from 0x3_ffffffff to 0x4_00000000:

  panic(cpu 6 ...): recount.c:414 Assertion failed: lhs->rsn_time_mach >= rhs->rsn_time_mach
                    (0x40000002f >= 0x4ffffffff)

-- the earlier snapshot read 0x4_ffffffff, 223 s in the future (_recount_enter_user). Every 2^32 ticks
(223.7 s at 19.2 MHz) such a read can happen; a DEVELOPMENT kernel asserts on the first one that lands
in recount, and any kernel's timers would see the time jump.

Linux's workaround (arm64_858921_read_cntvct_el0): read it twice; if bit 32 differs between the two, a
rollover came between them and the first is the right one, else the second. The kernel reads the counter
in four functions that matter (ml_get_hwclock, ml_get_timebase, ml_get_speculative_timebase,
ml_get_timebase_entropy; ml_memory_to_timebase_fence reads it into xzr, as a fence, and stays). Each of
those mrs becomes a branch to a stub in the zeros after __hib_text, still in __TEXT_EXEC:

  mrs  R, cntvct_el0          ; old
  mrs  S, cntvct_el0          ; new
  eor  S, S, R                ; what changed
  tbnz S, #32, 1f             ; bit 32 changed: old
  eor  R, R, S                ; else new
1:b    back

S is a register that is dead at each place (x9 in ml_get_hwclock, x12 in the other three).
Every instruction replaced is checked against what this kernel has there.
"""
import struct
import sys

DELTA = 0xFFFFFFF007004000          # vm address - file offset, __TEXT_EXEC of this kernel
CAVE = 0xFFFFFFF007ADC200           # after __hib_text (ends 0x...adc1f0); __TEXT_EXEC goes on to 0x...ae0000


def mrs_cntvct(rt):
    return 0xD53BE040 | rt


def eor(rd, rn, rm):
    return 0xCA000000 | (rm << 16) | (rn << 5) | rd


def tbnz32(rt, at, target):
    return 0xB7000000 | ((((target - at) >> 2) & 0x3FFF) << 5) | rt


def b(at, target):
    return 0x14000000 | (((target - at) >> 2) & 0x3FFFFFF)


# (where the mrs is, its register, a dead register there)
SITES = [
    (0xFFFFFFF0074654C8, 0, 9),     # _ml_get_hwclock+0x4
    (0xFFFFFFF0074654E4, 10, 12),   # _ml_get_timebase+0x14
    (0xFFFFFFF007465548, 11, 12),   # _ml_get_speculative_timebase+0x18
    (0xFFFFFFF007465578, 11, 12),   # _ml_get_timebase_entropy+0x18
]
STUB = 6 * 4


def main(src, dst):
    d = bytearray(open(src, 'rb').read())

    def get(va):
        return struct.unpack_from('<I', d, va - DELTA)[0]

    def put(va, w):
        struct.pack_into('<I', d, va - DELTA, w)

    done = 0
    for i, (site, r, s) in enumerate(SITES):
        stub = CAVE + i * STUB
        code = [mrs_cntvct(r), mrs_cntvct(s), eor(s, s, r), tbnz32(s, stub + 12, stub + 20), eor(r, r, s),
                b(stub + 20, site + 4)]
        branch = b(site, stub)
        have = get(site)
        if have == branch and all(get(stub + 4 * k) == w for k, w in enumerate(code)):
            continue
        if have != mrs_cntvct(r):
            sys.exit(f'{src}: {site:#x} holds {have:08x}, not mrs x{r}, cntvct_el0: not the kernel this is for')
        for k in range(len(code)):
            if get(stub + 4 * k) != 0:
                sys.exit(f'{src}: {stub + 4 * k:#x} is not free')
        for k, w in enumerate(code):
            put(stub + 4 * k, w)
        put(site, branch)
        done += 1
    open(dst, 'wb').write(d)
    print(f'{dst}: {done} of {len(SITES)} counter reads now read twice (erratum 858921)')


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[-1])
