#!/usr/bin/env python3
"""Make an empty journaled HFSX volume (case-sensitive HFS+) for iOS's /private/var, without newfs_hfs.

usage: mkhfs.py --size BYTES -o PREFIX [--name Data] [--journal MB] [--catalog MB] [--image FILE]
                [--at BYTE --device-size BYTES]     the volume is a piece of a bigger partition

The kernel's HFS (bsd/hfs, hfs-627) mounts the data store on /private/var with boot-arg var_disk=1
(userland src/init.c, mount_var_disk). It refuses a dirty volume without a journal ("cannot mount
dirty non-journaled volumes"), and on this phone every run ends in a forced reset, so the volume is
journaled. The journal itself is left to the kernel: its info block carries kJIJournalNeedInitMask,
and the first mount calls journal_create() over the space reserved for it (hfs_early_journal_init).

Only what a mount reads is made: the volume header (and the alternate one in the last 1 KB), the
allocation bitmap, the extents B-tree (a header node), the catalog B-tree (a header node and one leaf
with the root folder and its thread), the journal info block and the reserved journal. Free space
keeps whatever the partition holds: nothing reads a block the bitmap says is free.

Output, for a partition of BYTES (a multiple of 4096):
  PREFIX.head  the volume's first blocks, everything up to the end of the journal, to write at 0
  PREFIX.tail  its last block (the alternate volume header), to write at BYTES - 4096
  PREFIX.sh    the dd commands for the phone's recovery (argument: the block device)
--image FILE also writes the whole volume as one (sparse) file, for checking it with other tools.
"""
import argparse
import os
import struct
import time
import uuid

BS = 4096                         # allocation block size and B-tree node size
HFS_EPOCH = 2082844800            # seconds from 1904-01-01 to 1970-01-01

# hfs_format.h
kHFSXSigWord = 0x4858             # 'HX'
kHFSXVersion = 5
kHFSJMountVersion = 0x4846534A    # 'HFSJ'
kHFSVolumeUnmountedMask = 1 << 8
kHFSVolumeJournaledMask = 1 << 13
kHFSUnusedNodeFixMask = 1 << 31         # the B-trees' unused nodes are zeros, as they are here: without it the kernel's first
                                        # mount writes every one of them, a block at a time (QEMU, 16.12: three minutes)
kHFSRootParentID = 1
kHFSRootFolderID = 2
kHFSFirstUserCatalogNodeID = 16
kHFSPlusFolderRecord = 1
kHFSPlusFolderThreadRecord = 3
kBTLeafNode, kBTHeaderNode = -1, 1
kBTBigKeysMask, kBTVariableIndexKeysMask = 2, 4
kHFSBinaryCompare = 0xBC
kHFSPlusExtentKeyMaximumLength = 10
kHFSPlusCatalogKeyMaximumLength = 516
kJIJournalInFSMask, kJIJournalNeedInitMask = 1, 4


def fork(logical, clump, start, count):
    """HFSPlusForkData: one extent."""
    ext = struct.pack('>II', start, count) + b'\0' * 56
    return struct.pack('>QII', logical, clump, count) + ext


def node_with(records, kind, height, flink=0):
    """A B-tree node: descriptor, records, and the offsets to them from the end (last one: free space)."""
    node = bytearray(BS)
    struct.pack_into('>IIbBHH', node, 0, flink, 0, kind, height, len(records), 0)
    off = 14
    offsets = []
    for r in records:
        assert len(r) % 2 == 0
        offsets.append(off)
        node[off:off + len(r)] = r
        off += len(r)
    offsets.append(off)
    for i, o in enumerate(offsets):
        struct.pack_into('>H', node, BS - 2 * (i + 1), o)
    assert off <= BS - 2 * len(offsets)
    return bytes(node)


def header_node(depth, root, leaf_records, first_leaf, last_leaf, total_nodes, used_nodes, clump,
                max_key, compare, attributes):
    hdr = struct.pack('>HIIIIHHIIHIBBI', depth, root, leaf_records, first_leaf, last_leaf, BS, max_key,
                      total_nodes, total_nodes - used_nodes, 0, clump, 0, compare, attributes) + b'\0' * 64
    assert len(hdr) == 106
    user = b'\0' * 128
    map_len = BS - 14 - 106 - 128 - 4 * 2
    bitmap = bytearray(map_len)
    for n in range(used_nodes):            # nodes 0 .. used-1 are in use
        bitmap[n >> 3] |= 0x80 >> (n & 7)
    assert total_nodes <= map_len * 8
    return node_with([hdr, user, bytes(bitmap)], kBTHeaderNode, 0)


def uni(name):
    u = name.encode('utf-16-be')
    return struct.pack('>H', len(u) // 2) + u


def catalog_key(parent, name):
    body = struct.pack('>I', parent) + uni(name)
    return struct.pack('>H', len(body)) + body


def build(size, name, journal_bytes, now, catalog_bytes=8 << 20):
    # The volume is the partition's whole allocation blocks; a partial block at its end is left out
    # of it (willow's userdata is 3584 bytes past a multiple of 4096). The alternate volume header
    # goes both where the filesystem ends (totalBlocks * 4096 - 1024) and where the partition ends
    # (size - 1024): the kernel keeps them apart (hfs_fs_avh_sector, hfs_partition_avh_sector).
    if size % 512:
        raise SystemExit('size %d is not a multiple of 512' % size)
    total = size // BS
    bitmap_bytes = (total + 7) // 8
    bitmap_blocks = (bitmap_bytes + BS - 1) // BS
    ext_blocks = 256                      # 1 MB extents B-tree: 256 nodes
    cat_blocks = catalog_bytes // BS      # 8 MB catalog B-tree: 2048 nodes (it grows when it must)
    jnl_blocks = journal_bytes // BS

    # layout, in allocation blocks
    b_bitmap = 1
    b_ext = b_bitmap + bitmap_blocks
    b_cat = b_ext + ext_blocks
    b_jib = b_cat + cat_blocks
    b_jnl = b_jib + 1
    head_blocks = b_jnl + jnl_blocks
    used = head_blocks + 1                # + the last block (alternate volume header)
    if used >= total:
        raise SystemExit('volume too small')

    hfs_now = int(now) + HFS_EPOCH
    head = bytearray(head_blocks * BS)

    # allocation bitmap: blocks 0 .. head_blocks-1 and the last one
    bm = bytearray(bitmap_blocks * BS)
    full, rest = divmod(head_blocks, 8)
    bm[:full] = b'\xff' * full
    for i in range(rest):
        bm[full] |= 0x80 >> i
    last = total - 1
    bm[last >> 3] |= 0x80 >> (last & 7)
    head[b_bitmap * BS:(b_bitmap + bitmap_blocks) * BS] = bm

    # extents B-tree: empty, a header node only
    head[b_ext * BS:(b_ext + 1) * BS] = header_node(0, 0, 0, 0, 0, ext_blocks, 1, ext_blocks * BS,
                                                     kHFSPlusExtentKeyMaximumLength, 0, kBTBigKeysMask)

    # catalog B-tree: header node, and leaf node 1 with the root folder and its thread
    folder = struct.pack('>hHII5I', kHFSPlusFolderRecord, 0, 0, kHFSRootFolderID,
                         hfs_now, hfs_now, hfs_now, hfs_now, 0)
    folder += struct.pack('>IIBBHI', 0, 0, 0, 0, 0o040755, 0)       # bsdInfo: root:wheel 0755
    folder += b'\0' * 16 + b'\0' * 16                                # userInfo, finderInfo
    folder += struct.pack('>II', 0, 0)                               # textEncoding, folderCount
    assert len(folder) == 88
    thread = struct.pack('>hhI', kHFSPlusFolderThreadRecord, 0, kHFSRootParentID) + uni(name)
    rec_folder = catalog_key(kHFSRootParentID, name) + folder      # key (1, name)
    rec_thread = catalog_key(kHFSRootFolderID, '') + thread        # key (2, "") sorts after
    head[b_cat * BS:(b_cat + 1) * BS] = header_node(1, 1, 2, 1, 1, cat_blocks, 2, cat_blocks * BS,
                                                     kHFSPlusCatalogKeyMaximumLength, kHFSBinaryCompare,
                                                     kBTBigKeysMask | kBTVariableIndexKeysMask)
    head[(b_cat + 1) * BS:(b_cat + 2) * BS] = node_with([rec_folder, rec_thread], kBTLeafNode, 1)

    # journal info block: the journal in this volume, to be made by the kernel at the first mount
    jib = struct.pack('>I', kJIJournalInFSMask | kJIJournalNeedInitMask) + b'\0' * 32
    jib += struct.pack('>QQ', b_jnl * BS, journal_bytes)
    head[b_jib * BS:b_jib * BS + len(jib)] = jib
    # (the journal's own blocks stay zero: journal_create() writes its header)

    # volume header
    vuuid = uuid.uuid4().bytes[:8]
    vh = struct.pack('>HHIII4I', kHFSXSigWord, kHFSXVersion,
                     kHFSVolumeUnmountedMask | kHFSVolumeJournaledMask | kHFSUnusedNodeFixMask, kHFSJMountVersion, b_jib,
                     hfs_now, hfs_now, 0, hfs_now)
    vh += struct.pack('>10I', 0, 0, BS, total, total - used, head_blocks, 65536, 65536,
                      kHFSFirstUserCatalogNodeID, 0)
    vh += struct.pack('>Q', 1)                                       # encodingsBitmap: MacRoman
    vh += b'\0' * 24 + vuuid                                         # finderInfo; [6..7] = volume UUID
    vh += fork(bitmap_blocks * BS, bitmap_blocks * BS, b_bitmap, bitmap_blocks)
    vh += fork(ext_blocks * BS, ext_blocks * BS, b_ext, ext_blocks)
    vh += fork(cat_blocks * BS, cat_blocks * BS, b_cat, cat_blocks)
    vh += fork(0, 0, 0, 0)                                           # attributes file: none yet
    vh += fork(0, 0, 0, 0)                                           # startup file: none
    assert len(vh) == 512
    head[1024:1024 + 512] = vh

    tail = bytearray(BS)
    tail[BS - 1024:BS - 1024 + 512] = vh                             # alternate header: size - 1024
    info = dict(total=total, free=total - used, bitmap=(b_bitmap, bitmap_blocks), extents=(b_ext, ext_blocks),
                catalog=(b_cat, cat_blocks), jib=b_jib, journal=(b_jnl, jnl_blocks), head_blocks=head_blocks)
    return bytes(head), bytes(tail), info


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--size', type=int, required=True, help='partition size in bytes')
    ap.add_argument('-o', '--output', required=True, help='prefix of the output files')
    ap.add_argument('--name', default='Data')
    ap.add_argument('--journal', type=int, default=16, help='journal size in MB')
    ap.add_argument('--catalog', type=int, default=8, help='catalog B-tree size in MB')
    ap.add_argument('--at', type=int, default=0, help='where in the device the volume begins')
    ap.add_argument('--device-size', type=int, default=None, help='the whole device, when the volume is a piece of it')
    ap.add_argument('--image', help='also write the whole volume as one sparse file')
    ap.add_argument('--time', type=int, default=None, help='timestamps (seconds since 1970)')
    a = ap.parse_args()
    if a.at % BS or (a.at and (a.device_size is None or a.size % BS or a.at + a.size > a.device_size)):
        raise SystemExit('a piece of a device: whole blocks of it, inside it, and --device-size')
    head, tail, info = build(a.size, a.name, a.journal << 20, a.time if a.time is not None else time.time(),
                             a.catalog << 20)
    with open(a.output + '.head', 'wb') as f:
        f.write(head)
    with open(a.output + '.tail', 'wb') as f:
        f.write(tail)
    hb, last = len(head) // BS, a.size // BS - 1
    partial = a.size % BS != 0
    if partial:
        with open(a.output + '.avh', 'wb') as f:
            f.write(tail[BS - 1024:BS - 512])          # the header's 512 bytes, for size - 1024
    with open(a.output + '.sh', 'w', newline='\n') as f:
        f.write('#!/system/bin/sh\n# written by tools/mkhfs.py: an empty journaled HFSX volume "%s"\n' % a.name)
        f.write('set -e\nDEV="$1"\n[ -b "$DEV" ] || { echo "no block device: $DEV"; exit 1; }\n')
        f.write('[ "$(blockdev --getsize64 "$DEV")" = %d ] || { echo "size of $DEV is not %d"; exit 1; }\n'
                % (a.device_size or a.size, a.device_size or a.size))
        f.write('cd "$(dirname "$0")"\n')
        base = a.at // BS
        f.write('dd if=%s.head of="$DEV" bs=4096 seek=%d count=%d conv=notrunc\n' % (os.path.basename(a.output), base, hb))
        f.write('dd if=%s.tail of="$DEV" bs=4096 seek=%d count=1 conv=notrunc\n' % (os.path.basename(a.output), base + last))
        if partial:
            f.write('dd if=%s.avh of="$DEV" bs=512 seek=%d count=1 conv=notrunc\n'
                    % (os.path.basename(a.output), (a.size - 1024) // 512))
        if not partial:
            # read back: what the device holds is what was made here
            f.write('sync\necho 3 > /proc/sys/vm/drop_caches 2>/dev/null || true\n')
            for part, at, n in (('head', base, hb), ('tail', base + last, 1)):
                f.write('[ "$(dd if="$DEV" bs=4096 skip=%d count=%d 2>/dev/null | sha256sum | cut -d" " -f1)" = '
                        '"$(sha256sum < %s.%s | cut -d" " -f1)" ] || { echo "mkhfs: %s.%s READS BACK DIFFERENT"; exit 1; }\n'
                        % (at, n, os.path.basename(a.output), part, os.path.basename(a.output), part))
        f.write('sync\necho "mkhfs: written"\n')
    if a.image:
        with open(a.image, 'wb') as f:
            f.write(head)
            f.seek(last * BS)
            f.write(tail)
            if partial:
                f.seek(a.size - 1024)
                f.write(tail[BS - 1024:BS - 512])
                f.truncate(a.size)
    print('mkhfs.py: %d blocks of %d, %d free; bitmap %s, extents %s, catalog %s, journal info %d, journal %s'
          % (info['total'], BS, info['free'], info['bitmap'], info['extents'], info['catalog'], info['jib'],
             info['journal']))
    print('mkhfs.py: %s.head (%d bytes) at 0, %s.tail at %d' % (a.output, len(head), a.output, a.size - BS))


if __name__ == '__main__':
    main()
