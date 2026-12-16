#ifndef BOOT_MENU_H
#define BOOT_MENU_H

#include "efi.h"
#include "font8x16.h"
#include "menu_paint.h"

/* iOS Dark Mode Color Palette (32-bit ARGB) */
#define COLOR_BG            0xFF0A0A0CU  /* Deep OLED Black */
#define COLOR_CARD_BG       0xFF1C1C1EU  /* iOS System Gray 6 */
#define COLOR_CARD_BORDER   0xFF2C2C2EU  /* iOS Separator */
#define COLOR_CARD_SEL      0xFF0A84FFU  /* iOS Vibrant Blue */
#define COLOR_CARD_SEL_BD   0xFF007AFFU  /* Apple Accent Blue */
#define COLOR_TEXT_WHITE    0xFFFFFFFFU  /* Primary Text */
#define COLOR_TEXT_GRAY     0xFF8E8E93U  /* Secondary Text */
#define COLOR_TEXT_DIM      0xFF636366U  /* Footnote Text */
#define COLOR_TEXT_YELLOW   0xFFFFD60AU  /* Countdown Accent */
#define COLOR_TEXT_SEL_DESC 0xFFDCEDFFU  /* Selected Description */

static inline void
fb_put_pixel(uint32_t x, uint32_t y, uint32_t color)
{
	if (SCREEN.base != 0 && x < SCREEN.width && y < SCREEN.height) {
		*(volatile uint32_t *)(SCREEN.base + y * SCREEN.stride + x * 4) = color;
	}
}

static void
fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color)
{
	if (SCREEN.base == 0 || x >= SCREEN.width || y >= SCREEN.height) return;
	if (x + w > SCREEN.width) w = SCREEN.width - x;
	if (y + h > SCREEN.height) h = SCREEN.height - y;
	for (uint32_t row = 0; row < h; row++) {
		volatile uint32_t *p = (volatile uint32_t *)(SCREEN.base + (y + row) * SCREEN.stride + x * 4);
		for (uint32_t col = 0; col < w; col++) {
			p[col] = color;
		}
	}
}

static void
fb_draw_char(uint32_t x, uint32_t y, char c, uint32_t color, int scale)
{
	if (c < 32 || c > 127) c = ' ';
	const uint8_t *bitmap = font8x16[(uint8_t)c - 32];
	for (int row = 0; row < 16; row++) {
		uint8_t byte = bitmap[row];
		for (int col = 0; col < 8; col++) {
			if (byte & (0x80 >> col)) {
				for (int sy = 0; sy < scale; sy++) {
					for (int sx = 0; sx < scale; sx++) {
						fb_put_pixel(x + col * scale + sx, y + row * scale + sy, color);
					}
				}
			}
		}
	}
}

static void
fb_draw_apple_logo(uint32_t cx, uint32_t cy, int scale, uint32_t color)
{
	int half_w = 80 * scale;
	int half_h = 100 * scale;
	int min_x = (int)cx - half_w;
	int max_x = (int)cx + half_w;
	int min_y = (int)cy - half_h;
	int max_y = (int)cy + half_h;

	for (int y = min_y; y < max_y; y++) {
		for (int x = min_x; x < max_x; x++) {
			int lx = (x - min_x) / scale;
			int ly = (y - min_y) / scale;
			if (lx < 0 || lx >= 160 || ly < 0 || ly >= 200) continue;

			/* Leaf */
			int dx_l = lx - 82;
			int dy_l = ly - 32;
			int u = (dx_l * 7 - dy_l * 7);
			int v = (dx_l * 7 + dy_l * 7);
			if ((u * u) / 60000 + (v * v) / 15000 <= 1 && u > -50) {
				fb_put_pixel((uint32_t)x, (uint32_t)y, color);
				continue;
			}

			/* Apple body */
			int dx1 = lx - 62;
			int dy1 = (ly - 115) * 95 / 100;
			int dx2 = lx - 98;
			int dy2 = (ly - 115) * 95 / 100;
			int d_left_sq = dx1 * dx1 + dy1 * dy1;
			int d_right_sq = dx2 * dx2 + dy2 * dy2;
			int d_top_sq = (lx - 80) * (lx - 80) + (ly - 75) * (ly - 75);
			int d_bot_sq = (lx - 80) * (lx - 80) + (ly - 165) * (ly - 165);
			int d_bite_sq = (lx - 138) * (lx - 138) + (ly - 110) * (ly - 110);

			int in_body = (d_left_sq < 46 * 46 || d_right_sq < 46 * 46 || (lx >= 45 && lx <= 115 && ly > 75 && ly < 155));
			if (in_body) {
				if (d_top_sq < 18 * 18 && ly < 85) continue;
				if (d_bot_sq < 18 * 18 && ly > 150) continue;
				if (d_bite_sq < 32 * 32) continue;
				fb_put_pixel((uint32_t)x, (uint32_t)y, color);
			}
		}
	}
}

static void
fb_draw_string(uint32_t x, uint32_t y, const char *str, uint32_t color, int scale)
{
	while (*str) {
		fb_draw_char(x, y, *str++, color, scale);
		x += 8 * scale;
	}
}

static void
fb_draw_string_centered(uint32_t y, const char *str, uint32_t color, int scale)
{
	uint32_t len = 0;
	for (const char *s = str; *s; s++) len++;
	uint32_t width = len * 8 * scale;
	uint32_t x = (SCREEN.width > width) ? (SCREEN.width - width) / 2 : 0;
	fb_draw_string(x, y, str, color, scale);
}

static void
fb_draw_card(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t fill_color, uint32_t border_color)
{
	fb_fill_rect(x, y, w, h, fill_color);
	/* Top and Bottom borders (2px) */
	fb_fill_rect(x, y, w, 2, border_color);
	fb_fill_rect(x, y + h - 2, w, 2, border_color);
	/* Left and Right borders (2px) */
	fb_fill_rect(x, y, 2, h, border_color);
	fb_fill_rect(x + w - 2, y, 2, h, border_color);
}

/*
 * A key in the menu: moves `*selected`, or chooses. Returns the choice, or -1 to go on.
 * (Mu-Silicium gives the volume keys as up and down, power as a confirming key.)
 */
static int
menu_key(const efi_input_key *key, int *selected)
{
	int prev = *selected;

	if (key->scan_code == 0x01 || key->unicode_char == 'w' || key->unicode_char == 'W') {
		*selected = (*selected + MENU_ITEMS - 1) % MENU_ITEMS;
	} else if (key->scan_code == 0x02 || key->unicode_char == 's' || key->unicode_char == 'S') {
		*selected = (*selected + 1) % MENU_ITEMS;
	} else if (key->scan_code == 0x17 || key->scan_code == 0x18 || key->unicode_char == '\r' ||
	    key->unicode_char == '\n' || key->unicode_char == ' ') {
		return *selected;
	} else if (key->unicode_char >= '1' && key->unicode_char < '1' + MENU_ITEMS) {
		*selected = key->unicode_char - '1';
		menu_paint_row(prev, 0);
		menu_paint_row(*selected, 1);
		return *selected;
	}
	if (prev != *selected) {
		menu_paint_row(prev, 0);
		menu_paint_row(*selected, 1);
	}
	return -1;
}

/* willow: the battery's line, read again once a second (`again`: drawn even if it was read just now). */
static void
menu_battery(int again)
{
	static struct menu_battery shown;
	static uint64_t read_at;
	uint64_t now = READ_SYSREG(CNTVCT_EL0), freq = READ_SYSREG(CNTFRQ_EL0);
	struct qg_reading qg = { 0, 0, -1, -1, 0 };

	if (read_at == 0 || now - read_at >= freq) {
		uint8_t usb = 0, limit = 0;

		read_at = now;
		shown.there = qg_poll(&qg) && qg.soc_percent >= 0;
		shown.percent = qg.soc_percent;
		shown.millivolts = qg.vbat_mv;
		shown.out_ma = qg.ibat_ma;
		/* (the PMI632's charger: USBIN's status, bit 4 plugged in; the adaptive input limit, 50 mA a step) */
		shown.plugged = spmi_read8(0x213, 0x10, &usb) && (usb & 0x10) != 0;
		shown.input_ma = spmi_read8(0x211, 0x08, &limit) ? limit * 50 : 0;
		again = 1;
	}
	if (again) {
		menu_paint_battery(&shown);
	}
}

/* willow: the language card chosen: English <-> Polish, kept for the next start, the menu drawn again in it. */
static void
menu_toggle_language(int selected)
{
	willow_lang = willow_lang == WILLOW_LANG_PL ? WILLOW_LANG_EN : WILLOW_LANG_PL;
	menu_paint_all(selected);
	menu_battery(1);
	menu_paint_status(-1, 0);
	willow_lang_save();
}

/*
 * The boot menu (menu_paint.h draws it): 6 s to press a key (the user asked for more than 3: never
 * shorter), then the first entry; after a key, the choice waits for power, and after 10 s
 * without a key the entry selected is taken.
 */
static int
ios_boot_menu(void)
{
	const int max_ticks = 60;
	int ticks_left = max_ticks, idle = 0, selected = 0, choice;
	efi_simple_text_input *cin = (efi_simple_text_input *)ST->con_in;
	efi_input_key key;

	if (SCREEN.base == 0 || SCREEN.width < MENU_CARD_X * 2 + MENU_CARD_W || SCREEN.height < 2300) {
		return 0; /* no panel, or not one this layout is for: the first entry */
	}
	menu_paint_all(selected);
	if (cin != NULL && cin->reset != NULL) {
		cin->reset(cin, 0);
	}
	while (ticks_left > 0) {
		menu_battery(0);
		menu_paint_status((ticks_left + 9) / 10, (max_ticks - ticks_left) * 1000 / max_ticks);
		if (cin != NULL && cin->read_key_stroke != NULL && cin->read_key_stroke(cin, &key) == 0 &&
		    (key.scan_code != 0 || key.unicode_char != 0)) {
			ticks_left = -1;
			menu_paint_status(-1, 0);
			if ((choice = menu_key(&key, &selected)) >= 0) {
				if (choice != MENU_LANGUAGE) {
					return choice;
				}
				menu_toggle_language(selected);
			}
			break;
		}
		BS->stall(100000);
		ticks_left--;
	}
	if (ticks_left == 0) {
		return 0;
	}
	for (;;) {
		if (cin != NULL && cin->read_key_stroke != NULL && cin->read_key_stroke(cin, &key) == 0 &&
		    (key.scan_code != 0 || key.unicode_char != 0)) {
			idle = 0;
			if ((choice = menu_key(&key, &selected)) >= 0) {
				if (choice != MENU_LANGUAGE) {
					return choice;
				}
				menu_toggle_language(selected);
			}
		}
		menu_battery(0);
		BS->stall(50000);
		if (++idle > 200) {
			return selected == MENU_LANGUAGE ? 0 : selected;        /* (the language card is no way to start: iOS) */
		}
	}
}

/*
 * The boot screen: from the hand-off until iOS draws its first frame -- backboardd's, 85-117 s
 * later in Runs 36-37 -- the loader's lines would otherwise stand on the panel and look like a hang.
 * The logo, a bar in Vista's manner (blocks that glide, menu_paint.h; it was one that filled by time), a line under
 * it. Drawn from core 0's watching loop (boot_screen_tick), a few columns at most 5 times a
 * second; it stops for good the moment probe pixels away from all of it are no longer its
 * background (iOS has the panel), or after BOOT_SCREEN_MAX_MS. The background is not pure black,
 * so that iOS's black frames count as a change.
 */
#define BOOT_SCREEN_FULL_MS 125000ULL
#define BOOT_SCREEN_MAX_MS  360000ULL

static int boot_screen_on;
static uint64_t boot_screen_t0, boot_screen_last;
static uint32_t boot_screen_drawn, boot_screen_line, boot_screen_phase;
static const uint16_t boot_probe_x[] = { 60, 380, 700, 1020 };
static const uint16_t boot_probe_y[] = { 80, 600, 1800, 2000, 2260 };   /* away from logo, bar, line */

static void
boot_screen_draw(void)
{
	if (SCREEN.base == 0 || SCREEN.height < BOOT_SCREEN_TEXT_Y + 40) {
		return;
	}
	boot_screen_paint();
	boot_screen_paint_vista(0);
	clean_dcache(SCREEN.base, SCREEN.base + (uint64_t)SCREEN.stride * SCREEN.height);
	boot_screen_t0 = boot_screen_last = READ_SYSREG(CNTVCT_EL0);
	boot_screen_drawn = 0;
	boot_screen_line = 0;
	boot_screen_phase = 0;
	boot_screen_on = 1;
}

/* How many probe pixels are no longer the boot screen's background. */
static int
boot_screen_changed(void)
{
	int n = 0;

	for (unsigned i = 0; i < sizeof(boot_probe_x) / sizeof(boot_probe_x[0]); i++) {
		for (unsigned j = 0; j < sizeof(boot_probe_y) / sizeof(boot_probe_y[0]); j++) {
			if (boot_probe_x[i] >= SCREEN.width || boot_probe_y[j] >= SCREEN.height) {
				continue;
			}
			uint64_t a = SCREEN.base + (uint64_t)boot_probe_y[j] * SCREEN.stride + (uint64_t)boot_probe_x[i] * 4;
			flush_dcache(a, a + 4);                 /* other cores wrote it: look at memory */
			n += ((*(volatile uint32_t *)a ^ BOOT_SCREEN_BG) & 0x00FFFFFFU) != 0;
		}
	}
	return n;
}

static void
boot_screen_tick(void)
{
	uint64_t now, freq, ms;
	uint32_t x, w;

	if (!boot_screen_on) {
		return;
	}
	now = READ_SYSREG(CNTVCT_EL0);
	freq = READ_SYSREG(CNTFRQ_EL0);
	if (freq == 0 || now - boot_screen_last < freq / 20) {   /* (20 a second: the Vista bar glides) */
		return;
	}
	boot_screen_last = now;
	ms = (now - boot_screen_t0) * 1000 / freq;
	if (boot_screen_changed() >= 3) {
		boot_screen_on = 0;
		print("boot screen: iOS has the panel after %d ms\n", ms);
		return;
	}
	if (ms >= BOOT_SCREEN_MAX_MS) {
		boot_screen_on = 0;
		print("boot screen: no frame of iOS in %d ms; left as it is\n", ms);
		return;
	}
	/* the line, when its time has come */
	{
		uint32_t line = boot_screen_line_for(ms);

		if (line != boot_screen_line) {
			boot_screen_line = line;
			boot_screen_paint_line(line);
			for (int r = BOOT_SCREEN_TEXT_Y - 42; r < BOOT_SCREEN_TEXT_Y + 16; r++) {
				uint64_t a = SCREEN.base + (uint64_t)r * SCREEN.stride + 80 * 4;
				clean_dcache(a, a + ((uint64_t)SCREEN.width - 160) * 4);
			}
		}
	}
	/* willow: the Vista bar's blocks where they are now (menu_paint.h), and only its rows to memory */
	x = (uint32_t)vista_bar_x();
	w = VISTA_BAR_W;
	boot_screen_paint_vista((uint32_t)ms);
	for (uint32_t r = BOOT_SCREEN_BAR_Y; r < BOOT_SCREEN_BAR_Y + VISTA_BAR_H; r++) {
		uint64_t a = SCREEN.base + (uint64_t)r * SCREEN.stride + (uint64_t)x * 4;
		clean_dcache(a, a + (uint64_t)w * 4);
	}
}

#endif /* BOOT_MENU_H */
