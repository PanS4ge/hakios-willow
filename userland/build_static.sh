#!/bin/bash
# Build our freestanding programs (libmini, no libraries) on Windows, with LLVM's clang and ld64.lld,
# into userland/obj/: build.sh does the same with xnu-clang. ld64.lld has no -static, so the link is a
# dynamic executable at the usual address, without chained fixups, that ../tools/macho_static.py then
# makes static (LC_UNIXTHREAD, no PIE). build_root_apfs.py takes obj/PROG over prebuilt/userland/PROG.
#   ./build_static.sh [PROG...]      default: init
set -e
cd "$(dirname "$0")"
LLVM="${LLVM:-/c/Program Files/LLVM/bin}"
CC=("$LLVM/clang.exe" --target=arm64-apple-ios16.0 -Os -ffreestanding -fno-stack-protector -fno-builtin -Wall -Wextra)
mkdir -p obj
"${CC[@]}" -Ilibmini -c libmini/mini.c -o obj/mini.o
"${CC[@]}" -c libmini/start.S -o obj/start.o
for prog in "${@:-init}"; do
	"${CC[@]}" -Ilibmini -c src/$prog.c -o obj/$prog.o
	MSYS_NO_PATHCONV=1 "$LLVM/clang.exe" --target=arm64-apple-ios16.0 -nostdlib -fuse-ld=lld \
		-Wl,-e,_start -Wl,-pagezero_size,0x100000000 -Wl,-no_fixup_chains -Wl,-headerpad,0x400 \
		-o obj/$prog.dyn obj/$prog.o obj/mini.o obj/start.o 2>&1 | grep -v "no_pie\|-static" || true
	python ../tools/macho_static.py obj/$prog.dyn obj/$prog
	rm -f obj/$prog.dyn obj/$prog.o
done
