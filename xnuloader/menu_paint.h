/*
 * What the boot menu, the restart message and the boot screen look like (ui.h draws). Only drawing:
 * the keys and the timing are boot_menu.h's. tools/render_menu.py draws these on the PC.
 * The panel: 1080 x 2340.
 */
#ifndef MENU_PAINT_H
#define MENU_PAINT_H

#include "ui.h"
#include "willow_lang.h"

#define MENU_BG             0xFF000000u
#define MENU_CARD           0xFF1C1C1Eu
#define MENU_CARD_SEL       0xFF2C2C2Eu
#define MENU_ACCENT         0xFF0A84FFu
#define MENU_TEXT           0xFFFFFFFFu
#define MENU_TEXT_2         0xFF98989Fu
#define MENU_TEXT_3         0xFF636366u
#define MENU_TRACK          0xFF2C2C2Eu

#define MENU_ITEMS          8
#define MENU_LANGUAGE       7               /* the last card: English <-> Polish (willow_lang.h), not a way to start */
#define MENU_CARD_X         60
#define MENU_CARD_W         960
#define MENU_CARD_H         120
#define MENU_CARD_R         32
#define MENU_CARD_GAP       12
#define MENU_CARD_Y0        790
#define MENU_ICON           92
#define MENU_STATUS_Y       1900            /* the countdown line's baseline; its bar under it */
#define MENU_BAR_W          520
#define MENU_BAR_H          10

struct menu_entry {
	const char *title[2], *subtitle[2];     /* English, Polish */
	enum ui_icon icon;
	uint32_t tile;
};

static const struct menu_entry menu_entries[MENU_ITEMS] = {
	{ { "iOS 16.5", "iOS 16.5" }, { "Smooth · scale 2 (750 x 1624)", "Płynnie · skala 2 (750 x 1624)" },
	    UI_ICON_PLAY, 0xFF0A84FFu },
	{ { "iOS 16.5 – sharp", "iOS 16.5 – ostro" }, { "Scale 3 (1125 x 2436) · slower", "Skala 3 (1125 x 2436) · wolniej" },
	    UI_ICON_PLAY, 0xFF5E5CE6u },
	{ { "iOS 16.5 – verbose", "iOS 16.5 – verbose" }, { "XNU kernel log on screen", "Log jądra XNU na ekranie" },
	    UI_ICON_TERMINAL, 0xFF48484Au },
	{ { "Restart", "Uruchom ponownie" }, { "Restart the phone", "Restart telefonu" }, UI_ICON_RESTART, 0xFF30D158u },
	{ { "OrangeFox Recovery", "OrangeFox Recovery" }, { "Restart to recovery", "Restart do recovery" },
	    UI_ICON_RECOVERY, 0xFFFF9F0Au },
	{ { "Fastboot", "Fastboot" }, { "Restart to the bootloader", "Restart do bootloadera" }, UI_ICON_FASTBOOT,
	    0xFFBF5AF2u },
	{ { "Power off", "Wyłącz telefon" }, { "Turn the phone off", "Wyłączenie zasilania" }, UI_ICON_POWER, 0xFFFF453Au },
	/* (its tile shows "EN" or "PL" instead of an icon; the subtitle in the other language) */
	{ { "Language: English", "Język: polski" }, { "Zmień na polski · switch to Polish", "Switch to English · zmień na angielski" },
	    UI_ICON_TERMINAL, 0xFF32ADE6u },
};

static int
menu_card_y(int i)
{
	return MENU_CARD_Y0 + i * (MENU_CARD_H + MENU_CARD_GAP);
}

static void
menu_paint_row(int i, int selected)
{
	const struct menu_entry *e = &menu_entries[i];
	int x = MENU_CARD_X, y = menu_card_y(i);
	uint32_t card = selected ? MENU_CARD_SEL : MENU_CARD;

	/* (the whole card again, over the page: a ring that was there goes) */
	ui_fill(x - 2, y - 2, MENU_CARD_W + 4, MENU_CARD_H + 4, MENU_BG);
	if (selected) {
		ui_round_rect(x, y, MENU_CARD_W, MENU_CARD_H, MENU_CARD_R, MENU_ACCENT, MENU_BG);
		ui_round_rect(x + 5, y + 5, MENU_CARD_W - 10, MENU_CARD_H - 10, MENU_CARD_R - 5, card, MENU_ACCENT);
	} else {
		ui_round_rect(x, y, MENU_CARD_W, MENU_CARD_H, MENU_CARD_R, card, MENU_BG);
	}
	if (i == MENU_LANGUAGE) {
		const char *t = TR("EN", "PL");
		int ty = y + (MENU_CARD_H - MENU_ICON) / 2;

		ui_round_rect(x + 30, ty, MENU_ICON, MENU_ICON, MENU_ICON * 23 / 100, e->tile, card);
		ui_text(x + 30 + (MENU_ICON - ui_text_width(&UI_FONT_ROW, t)) / 2, ty + MENU_ICON * 64 / 100, t, &UI_FONT_ROW,
		    0xFFFFFFFFu, e->tile);
	} else {
		ui_icon(e->icon, x + 30, y + (MENU_CARD_H - MENU_ICON) / 2, MENU_ICON, e->tile, card);
	}
	ui_text(x + 30 + MENU_ICON + 34, y + 53, e->title[willow_lang], &UI_FONT_ROW, MENU_TEXT, card);
	ui_text(x + 30 + MENU_ICON + 34, y + 93, e->subtitle[willow_lang], &UI_FONT_SMALL, MENU_TEXT_2, card);
	ui_text(x + MENU_CARD_W - 58, y + 73, "›", &UI_FONT_ROW, selected ? MENU_ACCENT : MENU_TEXT_3, card);
}

/*
 * The line under the cards: the countdown (seconds_left > 0, the bar full at `fraction` 1000),
 * or, once a key has been pressed (seconds_left < 0), how to choose.
 */
static void
menu_paint_status(int seconds_left, int fraction)
{
	char line[48];
	const char *head = TR("iOS starts in ", "iOS uruchomi się za ");
	int n = 0, bar_x = ((int)SCREEN.width - MENU_BAR_W) / 2, bar_y = MENU_STATUS_Y + 34;

	ui_fill(0, MENU_STATUS_Y - 50, (int)SCREEN.width, 110, MENU_BG);
	if (seconds_left < 0) {
		ui_text_centered(MENU_STATUS_Y, TR("Choose and press Power", "Wybierz i naciśnij Power"), &UI_FONT_TEXT, MENU_TEXT, MENU_BG);
		return;
	}
	while (*head != 0) {
		line[n++] = *head++;
	}
	line[n++] = (char)('0' + (seconds_left > 9 ? 9 : seconds_left));
	line[n++] = ' ';
	line[n++] = 's';
	line[n] = 0;
	ui_text_centered(MENU_STATUS_Y, line, &UI_FONT_TEXT, MENU_TEXT, MENU_BG);
	ui_round_rect(bar_x, bar_y, MENU_BAR_W, MENU_BAR_H, MENU_BAR_H / 2, MENU_TRACK, MENU_BG);
	if (fraction > 0) {
		int w = MENU_BAR_W * (fraction > 1000 ? 1000 : fraction) / 1000;
		ui_round_rect(bar_x, bar_y, w < MENU_BAR_H ? MENU_BAR_H : w, MENU_BAR_H, MENU_BAR_H / 2, MENU_ACCENT, MENU_TRACK);
	}
}

/*
 * willow: the battery as the PMIC measures it, above the emblem: the charge, and what is really going
 * on -- a cable in the socket is not yet charging (a computer's port may give less than the phone
 * takes), so the direction of the battery's own current decides, not the cable.
 */
#define MENU_BATTERY_Y      150             /* the first line's baseline */
#define MENU_GREEN          0xFF30D158u
#define MENU_ORANGE         0xFFFF9F0Au
#define MENU_RED            0xFFFF453Au

struct menu_battery {
	int there;                              /* 0: the gauge could not be read, nothing is drawn */
	int percent, millivolts;
	int out_ma;                             /* the battery's current: positive out of it, negative into it */
	int plugged, input_ma;                  /* the cable, and what the socket gives at most (0: not known) */
};

struct menu_line {
	char text[128];
	int length;
};

static void
menu_add(struct menu_line *l, const char *s)
{
	while (*s != 0 && l->length < (int)sizeof(l->text) - 1) {
		l->text[l->length++] = *s++;
	}
	l->text[l->length] = 0;
}

static void
menu_add_number(struct menu_line *l, int value)
{
	char digits[12];
	int n = sizeof(digits) - 1;

	digits[n] = 0;
	value = value < 0 ? -value : value;
	do {
		digits[--n] = (char)('0' + value % 10);
		value /= 10;
	} while (value != 0 && n > 0);
	menu_add(l, digits + n);
}

static void
menu_paint_battery(const struct menu_battery *b)
{
	struct menu_line head = { { 0 }, 0 }, rest = { { 0 }, 0 };
	int charging = b->out_ma < -20, draining = b->out_ma > 20;
	int bw = 64, bh = 32, gap = 22, x, y = MENU_BATTERY_Y - 28, fill;
	uint32_t color;

	ui_fill(0, MENU_BATTERY_Y - 50, (int)SCREEN.width, 130, MENU_BG);
	if (!b->there) {
		return;
	}
	color = b->percent < 15 ? MENU_RED : charging ? MENU_GREEN : b->plugged && draining ? MENU_ORANGE : MENU_TEXT;
	menu_add_number(&head, b->percent);
	menu_add(&head, "%  ·  ");
	menu_add(&head, charging ? TR("charging", "ładuje się") :
	    b->plugged && draining ? TR("plugged in, yet running down", "podpięty, ale się rozładowuje") :
	    !b->plugged ? TR("on battery", "na baterii") : b->percent >= 98 ? TR("charged", "naładowany") : TR("plugged in", "podpięty"));

	menu_add_number(&rest, (b->millivolts + 5) / 1000);
	menu_add(&rest, TR(".", ","));
	menu_add_number(&rest, (b->millivolts + 5) % 1000 / 100);
	menu_add_number(&rest, (b->millivolts + 5) % 100 / 10);
	menu_add(&rest, " V  ·  ");
	menu_add(&rest, charging ? TR("into the battery ", "do baterii ") : TR("out of the battery ", "z baterii "));
	menu_add_number(&rest, b->out_ma);
	menu_add(&rest, " mA");
	if (b->plugged && b->input_ma > 0) {
		menu_add(&rest, TR("  ·  the socket gives ", "  ·  gniazdo daje "));
		menu_add_number(&rest, b->input_ma);
		menu_add(&rest, " mA");
	}

	x = ((int)SCREEN.width - (bw + 8 + gap + ui_text_width(&UI_FONT_TEXT, head.text))) / 2;
	ui_round_rect(x, y, bw, bh, 9, MENU_TEXT_2, MENU_BG);
	ui_round_rect(x + 3, y + 3, bw - 6, bh - 6, 6, MENU_BG, MENU_TEXT_2);
	ui_fill(x + bw + 3, y + 10, 5, bh - 20, MENU_TEXT_2);
	fill = (bw - 12) * (b->percent > 100 ? 100 : b->percent < 0 ? 0 : b->percent) / 100;
	ui_fill(x + 6, y + 6, fill < 3 ? 3 : fill, bh - 12, color);
	ui_text(x + bw + 8 + gap, MENU_BATTERY_Y, head.text, &UI_FONT_TEXT, color, MENU_BG);
	ui_text_centered(MENU_BATTERY_Y + 52, rest.text, &UI_FONT_SMALL, MENU_TEXT_2, MENU_BG);
}

static void
menu_paint_all(int selected)
{
	ui_fill(0, 0, (int)SCREEN.width, (int)SCREEN.height, MENU_BG);
	ui_emblem((int)SCREEN.width / 2, 430, 190, MENU_BG);
	ui_text_centered(660, "HackiOS", &UI_FONT_TITLE, MENU_TEXT, MENU_BG);
	ui_text_centered(722, "iOS 16.5 · Redmi Note 8T", &UI_FONT_TEXT, MENU_TEXT_2, MENU_BG);
	for (int i = 0; i < MENU_ITEMS; i++) {
		menu_paint_row(i, i == selected);
	}
	ui_text_centered(2060, TR("Volume +/−  select     ·     Power  confirm", "Głośność +/−  wybór     ·     Power  zatwierdza"),
	    &UI_FONT_SMALL, MENU_TEXT_3, MENU_BG);
	ui_text_centered(2150, "github.com/PanS4ge", &UI_FONT_TEXT, MENU_TEXT_2, MENU_BG);
	ui_text_centered(2198, TR("by PanS4ge · code written together with Claude (Anthropic)",
	    "PanS4ge · kod pisany razem z Claude (Anthropic)"), &UI_FONT_SMALL, MENU_TEXT_3, MENU_BG);
	ui_text_centered(2250, "Mu-Silicium UEFI · XNU 8796.121.2", &UI_FONT_SMALL, 0xFF3A3A3Cu, MENU_BG);
}

/* A full screen with the logo and one line: "Restart do OrangeFox...". */
static void
menu_paint_message(const char *line)
{
	ui_fill(0, 0, (int)SCREEN.width, (int)SCREEN.height, MENU_BG);
	ui_emblem((int)SCREEN.width / 2, (int)SCREEN.height / 2 - 140, 230, MENU_BG);
	ui_text_centered((int)SCREEN.height / 2 + 120, line, &UI_FONT_ROW, MENU_TEXT, MENU_BG);
}

/*
 * The boot screen (boot_menu.h keeps it up until iOS draws): its own background, not pure black,
 * so that iOS's first black frame is a change. The logo and the bar keep away from the pixels it
 * probes (x 60, 380, 700, 1020; y 80, 600, 1800, 2000, 2260).
 */
#define BOOT_SCREEN_BG      0xFF0A0A0CU
#define BOOT_SCREEN_TRACK   0xFF2C2C2EU
#define BOOT_SCREEN_BAR_W   440
#define BOOT_SCREEN_BAR_H   8
#define BOOT_SCREEN_LOGO_Y  1170            /* the emblem's centre, the middle of the panel: 1055..1285 */
#define BOOT_SCREEN_BAR_Y   1430
#define BOOT_SCREEN_TEXT_Y  1515            /* the line's baseline */

/*
 * willow: the bar as Windows Vista's boot screen has it -- a dark frame, and three green blocks that
 * glide through it from left to right, again and again, for as long as the boot takes (it says
 * nothing of how far the boot is, and does not pretend to). boot_menu.h draws it some 20 times a
 * second, from the milliseconds since the hand-off.
 */
#define VISTA_BAR_W         340
#define VISTA_BAR_H         30
#define VISTA_INSET         4               /* the frame's two rings and a gap */
#define VISTA_BLOCK_W       26
#define VISTA_BLOCK_GAP     6
#define VISTA_BLOCKS        3
#define VISTA_PERIOD_MS     2200            /* one pass through */

static int
vista_bar_x(void)
{
	return SCREEN.width > VISTA_BAR_W ? ((int)SCREEN.width - VISTA_BAR_W) / 2 : 0;
}

static void
boot_screen_paint_vista_frame(void)
{
	int x = vista_bar_x(), y = BOOT_SCREEN_BAR_Y;

	ui_round_rect(x, y, VISTA_BAR_W, VISTA_BAR_H, 7, 0xFF6B6B70u, BOOT_SCREEN_BG);
	ui_round_rect(x + 1, y + 1, VISTA_BAR_W - 2, VISTA_BAR_H - 2, 6, 0xFF26262Au, 0xFF6B6B70u);
	ui_round_rect(x + 2, y + 2, VISTA_BAR_W - 4, VISTA_BAR_H - 4, 5, 0xFF000000u, 0xFF26262Au);
}

/* The inside of the frame, the blocks where they are `ms' into the boot. */
static void
boot_screen_paint_vista(uint32_t ms)
{
	int left = vista_bar_x() + VISTA_INSET, right = vista_bar_x() + VISTA_BAR_W - VISTA_INSET;
	int top = BOOT_SCREEN_BAR_Y + VISTA_INSET, h = VISTA_BAR_H - 2 * VISTA_INSET;
	int group = VISTA_BLOCKS * VISTA_BLOCK_W + (VISTA_BLOCKS - 1) * VISTA_BLOCK_GAP;
	int travel = (right - left) + group;
	int at = left - group + (int)((ms % VISTA_PERIOD_MS) * (uint32_t)travel / VISTA_PERIOD_MS);

	ui_fill(left, top, right - left, h, 0xFF000000u);
	for (int b = 0; b < VISTA_BLOCKS; b++) {
		int x0 = at + b * (VISTA_BLOCK_W + VISTA_BLOCK_GAP), x1 = x0 + VISTA_BLOCK_W;

		x0 = x0 < left ? left : x0;
		x1 = x1 > right ? right : x1;
		if (x1 <= x0) {
			continue;
		}
		for (int r = 0; r < h; r++) {
			/* a glassy green: light at the top, a band of shine, deep green below */
			uint32_t level = (uint32_t)(r * 255 / (h - 1)), color;

			color = r < h * 2 / 5 ? ui_mix(0xFFC8FFB4u, 0xFF5EE05Au, level * 5 / 2) : ui_mix(0xFF3CC83Cu, 0xFF14701Eu,
			    (uint32_t)((r - h * 2 / 5) * 255 / (h - h * 2 / 5)));
			ui_fill(x0, top + r, x1 - x0, 1, color);
		}
		/* its sides a shade darker, as Vista's blocks have them */
		if (x0 == at + b * (VISTA_BLOCK_W + VISTA_BLOCK_GAP)) {
			ui_fill(x0, top, 1, h, 0xFF1E8C24u);
		}
		if (x1 == at + b * (VISTA_BLOCK_W + VISTA_BLOCK_GAP) + VISTA_BLOCK_W) {
			ui_fill(x1 - 1, top, 1, h, 0xFF1E8C24u);
		}
	}
}

static void
boot_screen_paint(void)
{
	ui_fill(0, 0, (int)SCREEN.width, (int)SCREEN.height, BOOT_SCREEN_BG);
	ui_emblem((int)SCREEN.width / 2, BOOT_SCREEN_LOGO_Y, 230, BOOT_SCREEN_BG);
	boot_screen_paint_vista_frame();
	ui_text_centered(BOOT_SCREEN_TEXT_Y, TR("Starting iOS 16.5…", "Uruchamianie iOS 16.5…"), &UI_FONT_TEXT, MENU_TEXT_2, BOOT_SCREEN_BG);
}

/*
 * What the boot screen says as the seconds go by (from the hand-off; iOS's first frame comes some
 * 35 s in): a line a few seconds, to show that something is going on and that it is going well.
 */
static const struct {
	uint32_t from_ms;
	const char *line[2];                    /* English, Polish */
} boot_screen_lines[] = {
	{ 0, { "Starting iOS 16.5…", "Uruchamianie iOS 16.5…" } },
	{ 4000, { "Waking the XNU kernel…", "Budzę jądro XNU…" } },
	{ 9000, { "Spinning up the CPU and graphics…", "Rozkręcam procesor i grafikę…" } },
	{ 14000, { "Reading the file system…", "Wczytuję system plików…" } },
	{ 20000, { "Starting iOS services…", "Startują usługi iOS…" } },
	{ 27000, { "Just a moment, almost there…", "Jeszcze chwilka, już prawie…" } },
	{ 40000, { "Preparing the home screen…", "Przygotowuję ekran główny…" } },
	{ 70000, { "Thanks for waiting, nearly there!", "Dzięki za cierpliwość, zaraz będzie!" } },
	{ 110000, { "Taking longer than usual, but all is well", "Trwa dłużej niż zwykle, ale wszystko gra" } },
};
#define BOOT_SCREEN_LINES   (sizeof(boot_screen_lines) / sizeof(boot_screen_lines[0]))

/* The line for `ms` into the boot; returns its index. */
static unsigned
boot_screen_line_for(uint64_t ms)
{
	unsigned i = 0;

	while (i + 1 < BOOT_SCREEN_LINES && ms >= boot_screen_lines[i + 1].from_ms) {
		i++;
	}
	return i;
}

static void
boot_screen_paint_line(unsigned i)
{
	ui_fill(80, BOOT_SCREEN_TEXT_Y - 42, (int)SCREEN.width - 160, 58, BOOT_SCREEN_BG);
	ui_text_centered(BOOT_SCREEN_TEXT_Y, boot_screen_lines[i].line[willow_lang], &UI_FONT_TEXT, MENU_TEXT_2, BOOT_SCREEN_BG);
}


#endif /* MENU_PAINT_H */
