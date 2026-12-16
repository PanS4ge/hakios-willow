#!/usr/bin/env python3
"""Draw the loader's screens on the PC, with the loader's own drawing code (xnuloader/menu_paint.h):
render_menu.py [OUT_DIR]  ->  menu.png, menu_manual.png, message.png, boot_screen.png (English),
                              and the same with _pl (Polish)

menu_paint.h is built into a small Windows DLL (clang + lld-link, as the loader is) that draws into
a buffer of the panel's size.
"""
import ctypes
import os
import subprocess
import sys
import tempfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.normpath(os.path.join(HERE, '..', 'xnuloader'))
W, H = 1080, 2340

HARNESS = r'''
#include <stdint.h>
#include <stddef.h>
static struct { uint64_t base; uint32_t width, height, stride; } SCREEN;
#include "menu_paint.h"
__declspec(dllexport) void
set_lang(int lang)
{
	willow_lang = lang;
}
__declspec(dllexport) void
draw(uint32_t *buf, int which, int selected)
{
	SCREEN.base = (uint64_t)(uintptr_t)buf;
	SCREEN.width = %d;
	SCREEN.height = %d;
	SCREEN.stride = %d * 4;
	if (which == 0 || which == 1) {
		menu_paint_all(selected);
		{
			struct menu_battery b = { 1, which == 0 ? 27 : 64, which == 0 ? 3766 : 3998, which == 0 ? 216 : -860, 1,
				                      which == 0 ? 250 : 1500 };
			menu_paint_battery(&b);
		}
		menu_paint_status(which == 0 ? 3 : -1, which == 0 ? 330 : 0);
	} else if (which == 2) {
		menu_paint_message(TR("Restarting to OrangeFox…", "Restart do OrangeFox…"));
	} else {
		boot_screen_paint();
		boot_screen_paint_vista(900);
	}
}
''' % (W, H, W)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.getcwd()
    tmp = tempfile.mkdtemp()
    c, obj, dll = (os.path.join(tmp, n) for n in ('harness.c', 'harness.obj', 'menu.dll'))
    open(c, 'w', encoding='utf-8').write(HARNESS)
    subprocess.check_call(['clang', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-fno-builtin', '-O2',
                           '-Wall', '-Wno-unused-function', '-I', SRC, '-c', c, '-o', obj])
    subprocess.check_call(['lld-link', '/dll', '/noentry', '/nodefaultlib', '/out:' + dll, obj])
    lib = ctypes.CDLL(dll)
    for lang, suffix in ((0, ''), (1, '_pl')):
      lib.set_lang(lang)
      for which, name, sel in ((0, 'menu.png', 0), (1, 'menu_manual.png', 7), (2, 'message.png', 0),
                               (3, 'boot_screen.png', 0)):
        name = name.replace('.png', suffix + '.png')
        buf = (ctypes.c_uint32 * (W * H))()
        lib.draw(buf, which, sel)
        img = Image.frombuffer('RGBA', (W, H), bytes(buf), 'raw', 'BGRA', 0, 1).convert('RGB')
        img.save(os.path.join(out, name))
        print(os.path.join(out, name))


if __name__ == '__main__':
    main()
