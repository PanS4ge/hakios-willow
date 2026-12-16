#!/bin/bash
# Build the XNU loader as a freestanding AArch64 UEFI application.
set -e
cd "$(dirname "$0")"
clang --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar \
  -mgeneral-regs-only -O1 -Wall -Wextra -Wno-unused-parameter -c loader.c -o loader.obj
# /base: UEFI loads an image at its preferred address when that is free. The PE default (0x140000000)
# is in the middle of the phone's largest block of RAM, which XNU needs in one piece. Another device
# whose largest block holds 0xA1000000 sets LOADER_BASE (common/devices/<name>.conf) to free RAM outside it.
# willow's (the default here): 0x60000000-0x7dd00000 is free and too small for iOS. At 0xA1000000 the loader cut the 3 GB
# from 0x80000000 on in two and iOS got the upper 2496 MB; out of the way, it gets 3040. (0x61600000: Android's ramoops.)
lld-link /subsystem:efi_application /entry:efi_main /nodefaultlib /base:${LOADER_BASE:-0x62000000} /out:loader.efi loader.obj
ls -la loader.efi
