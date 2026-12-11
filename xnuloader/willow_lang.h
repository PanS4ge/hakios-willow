/*
 * willow: the loader's two languages. English unless Polish was chosen in the boot menu (its last
 * card); TR("English", "polski") picks the line. The choice lives in a file next to the loader on
 * its own partition (willow_lang_store.h); the drawing code needs only this, so that
 * tools/render_menu.py can draw both.
 */
#ifndef WILLOW_LANG_H
#define WILLOW_LANG_H

enum { WILLOW_LANG_EN = 0, WILLOW_LANG_PL = 1 };

static int willow_lang = WILLOW_LANG_EN;

#define TR(en, pl) (willow_lang == WILLOW_LANG_PL ? (pl) : (en))

#endif /* WILLOW_LANG_H */
