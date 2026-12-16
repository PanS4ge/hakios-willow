#!/usr/bin/env python3
"""Finish what 7-Zip leaves undone, on Windows, for files of an APFS image compressed with LZBITMAP.

usage: unzbm.py DIR...

7-Zip cannot decompress LZBITMAP ("Unsupported Method"); it extracts such a file as an empty file
with two NTFS alternate data streams, com.apple.decmpfs (the compression header, "fpmc") and
com.apple.ResourceFork (the compressed data in 64 KiB blocks behind a table of offsets). For every
such file below DIR this writes the real contents and removes the two streams. Type 14 keeps the
data in the resource fork; type 13 keeps it inline, after the 16-byte header. A block that did not
shrink is stored as it is behind one byte 0xff. The decompressor is libzbitmap (zbm.dll, build.sh),
the same code as ../../xnu-deps' unzbm.c. Exits 1 if any file is left compressed.
"""
import ctypes
import os
import struct
import sys

BLOCK = 0x10000
HERE = os.path.dirname(os.path.abspath(__file__))
DLL = os.path.join(HERE, 'zbm.dll')
if not os.path.isfile(DLL):
    sys.exit('unzbm.py: no zbm.dll yet: bash tools/unzbm/build.sh makes it (it needs LLVM)')
zbm = ctypes.CDLL(DLL)
zbm.zbm_decompress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t,
                               ctypes.POINTER(ctypes.c_size_t)]
zbm.zbm_decompress.restype = ctypes.c_int


def long_path(path):
    path = os.path.abspath(path)
    return path if path.startswith('\\\\?\\') else '\\\\?\\' + path


def block(data, want):
    if len(data) == want + 1 and data[0] == 0xFF:
        return data[1:]
    out = ctypes.create_string_buffer(want)
    got = ctypes.c_size_t(0)
    err = zbm.zbm_decompress(out, want, data, len(data), ctypes.byref(got))
    if err != 0 or got.value != want:
        raise ValueError(f'block does not decompress ({err}, {got.value} of {want})')
    return out.raw


def expand(path):
    with open(path + ':com.apple.decmpfs', 'rb') as f:
        header = f.read()
    if len(header) < 16 or header[:4] != b'fpmc':
        raise ValueError('no decmpfs header')
    kind, size = struct.unpack_from('<IQ', header, 4)
    if kind == 13:
        data = block(header[16:], size) if size else b''
    elif kind == 14:
        with open(path + ':com.apple.ResourceFork', 'rb') as f:
            fork = f.read()
        blocks = (size + BLOCK - 1) // BLOCK
        table = struct.unpack_from(f'<{blocks + 1}I', fork, 0)
        data = b''.join(block(fork[table[b]:table[b + 1]], min(BLOCK, size - b * BLOCK)) for b in range(blocks))
    else:
        return False  # another kind (7-Zip decompresses those itself): not ours
    with open(path, 'wb') as f:
        f.write(data)
    for stream in ('com.apple.decmpfs', 'com.apple.ResourceFork'):
        try:
            os.remove(path + ':' + stream)
        except FileNotFoundError:
            pass
    return True


def main(dirs):
    done = failed = 0
    for top in dirs:
        for root, _, files in os.walk(long_path(top)):
            for name in files:
                path = os.path.join(root, name)
                if os.path.getsize(path) != 0 or not os.path.exists(path + ':com.apple.decmpfs'):
                    continue
                try:
                    done += expand(path)
                except (OSError, ValueError, struct.error) as error:
                    failed += 1
                    print(f'unzbm: {path[4:]}: {error}', file=sys.stderr)
    print(f'unzbm: {done} files expanded, {failed} failed')
    return 1 if failed else 0


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1:]))
