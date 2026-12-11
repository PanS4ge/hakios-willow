#!/usr/bin/env python3
"""Let the prebuilt kernel write /var's store into willow's userdata: patch_kernel_store.py KERNEL [OUT]

The prebuilt kernel (bsd/dev/redwood_ufs.c as it was) takes writes (ufs_write=1) only into a
partition named "darwin" that begins at LBA 25374720 of unit 0, is 5242875 blocks long and has
blocks of 4096 bytes: redwood's partition. willow has none; its store is userdata (blocks of 512),
which the loader offers instead (xnuloader/loader.c, willow_data_store). Four places of the
partition choice at boot are changed:

  the name test   strncmp(name, "darwin", 7); cbnz -> cmp x22, x26; b.ne next  (the partition
                  the loader offers, x22 = its index, x26 = this one's: the loader proves it by
                  its GPT entry -- name, both GUIDs, first and last LBA, unit -- before it offers)
  where it begins b.ne -> nop
  how long it is  b.ne -> nop
  4096-byte blocks b.ne -> nop

What stays: ufs_write=1, the loader's write_first of 2042368 blocks of 4096, the offered index,
not a whole unit, unit 0. The write path itself works in the partition's own blocks (offset /
block size, both checked for alignment and against the partition's end); its own lower bound is
LBA 2042368 (1 GB in blocks of 512), below the loader's, which refuses anything before byte
8365539328 -- and the store begins at 8 GiB (userland/src/var_store.c).
And ufs_cwrite's lower bound becomes a byte offset (8365539328), the same for any block size.
Every instruction is checked against what the kernel this was made for has there.
"""
import struct
import sys

DELTA = 0xFFFFFFF007004000          # vm address - file offset, __TEXT_EXEC of this kernel
NOP = 0xD503201F


def b_cond(at, target, cond):
    return 0x54000000 | ((((target - at) >> 2) & 0x7FFFF) << 5) | cond


def cbnz_w(at, target, rt):
    return 0x35000000 | ((((target - at) >> 2) & 0x7FFFF) << 5) | rt


NEXT = 0xFFFFFFF0074C7858           # the loop's next partition
WHY = 0xFFFFFFF0074C784C            # print "no write will be asked for: <why>", next
STRNCMP = 0xFFFFFFF007466690

# (address, what is there, what it becomes)
PATCHES = [
    (0xFFFFFFF0074C7874, 0xAA1303E1, 0xEB1A02DF),                     # mov x1, x19 -> cmp x22, x26
    (0xFFFFFFF0074C7878, 0x528000E2, b_cond(0xFFFFFFF0074C7878, NEXT, 1)),  # mov w2, #7 -> b.ne next
    (0xFFFFFFF0074C787C, 0x94000000 | (((STRNCMP - 0xFFFFFFF0074C787C) >> 2) & 0x3FFFFFF), NOP),  # bl strncmp
    (0xFFFFFFF0074C7880, cbnz_w(0xFFFFFFF0074C7880, NEXT, 0), NOP),  # cbnz w0, next
    (0xFFFFFFF0074C78CC, b_cond(0xFFFFFFF0074C78CC, WHY, 1), NOP),   # start_lba != 25374720
    (0xFFFFFFF0074C78E8, b_cond(0xFFFFFFF0074C78E8, WHY, 1), NOP),   # blocks != 5242875
    (0xFFFFFFF0074C78FC, b_cond(0xFFFFFFF0074C78FC, WHY, 1), NOP),   # block_size != 4096
    # ufs_cwrite's lower bound, (offset / block size) >> 9 >= 0xf95, is 2042368 blocks of 4096 only
    # when blocks are 4096 bytes; in userdata's 512 it lets writes from byte 1045692416 through. In
    # bytes, offset >> 21 >= 0xf95 (x1: the offset, from [sp,#0x20]; x9 is not read again before
    # 0x...4c9fbc sets it): byte 8365539328 on, the loader's own bound, whatever the block size.
    (0xFFFFFFF0074C9FB0, 0xD349FD29, 0xD355FC29),                     # lsr x9, x9, #9 -> lsr x9, x1, #21
]


def main(src, dst):
    d = bytearray(open(src, 'rb').read())
    done = 0
    for va, old, new in PATCHES:
        off = va - DELTA
        have = struct.unpack_from('<I', d, off)[0]
        if have == new:
            continue
        if have != old:
            sys.exit(f'{src}: {va:#x} holds {have:08x}, not {old:08x}: not the kernel this patch is for')
        struct.pack_into('<I', d, off, new)
        done += 1
    open(dst, 'wb').write(d)
    print(f'{dst}: {done} of {len(PATCHES)} instructions changed: the store may be the partition the loader offers')


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[-1])
