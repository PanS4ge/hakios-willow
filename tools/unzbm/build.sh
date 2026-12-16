#!/bin/bash
# zbm.dll: libzbitmap's decompressor for unzbm.py on Windows, with no C runtime (clang + lld-link from LLVM)
set -e
cd "$(dirname "$0")"
LLVM="${LLVM:-/c/Program Files/LLVM/bin}"
for f in libzbitmap mem; do
	"$LLVM/clang.exe" --target=x86_64-pc-windows-msvc -O2 -ffreestanding -fno-builtin -fno-stack-protector -Istub -c $f.c -o $f.obj
done
MSYS_NO_PATHCONV=1 "$LLVM/lld-link.exe" /dll /noentry /nodefaultlib /machine:x64 /export:zbm_decompress /out:zbm.dll libzbitmap.obj mem.obj
rm -f libzbitmap.obj mem.obj zbm.lib zbm.exp
