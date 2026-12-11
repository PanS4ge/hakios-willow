/*
 * Drawing for the loader's own screens (the boot menu, the boot screen, the restart message):
 * smooth text (ui_font.h, made by tools/make_ui_font.py), rounded cards and simple icons, all
 * edges anti-aliased by 4x4 supersampling -- in integers only (the loader is built with
 * -mgeneral-regs-only). Needs SCREEN (the framebuffer: base, width, height, stride). Every shape
 * is drawn over a known background colour (its `bg`), so nothing is read back from the panel.
 */
#ifndef UI_H
#define UI_H

#include "ui_font.h"

static inline uint32_t
ui_mix(uint32_t bg, uint32_t fg, uint32_t a)
{
	uint32_t out = 0xFF000000u;

	if (a >= 255) {
		return fg | 0xFF000000u;
	}
	for (int s = 0; s < 24; s += 8) {
		uint32_t b = (bg >> s) & 0xff, f = (fg >> s) & 0xff;
		out |= ((b * (255 - a) + f * a + 127) / 255) << s;
	}
	return out;
}

static inline void
ui_px(int x, int y, uint32_t color)
{
	if (SCREEN.base != 0 && x >= 0 && y >= 0 && (uint32_t)x < SCREEN.width && (uint32_t)y < SCREEN.height) {
		*(volatile uint32_t *)(uintptr_t)(SCREEN.base + (uint64_t)y * SCREEN.stride + (uint64_t)x * 4) = color;
	}
}

static void
ui_fill(int x, int y, int w, int h, uint32_t color)
{
	if (SCREEN.base == 0) {
		return;
	}
	if (x < 0) {
		w += x;
		x = 0;
	}
	if (y < 0) {
		h += y;
		y = 0;
	}
	if (x + w > (int)SCREEN.width) {
		w = (int)SCREEN.width - x;
	}
	if (y + h > (int)SCREEN.height) {
		h = (int)SCREEN.height - y;
	}
	for (int r = 0; r < h; r++) {
		volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)(SCREEN.base + (uint64_t)(y + r) * SCREEN.stride +
		    (uint64_t)x * 4);
		for (int c = 0; c < w; c++) {
			p[c] = color;
		}
	}
}

/* ---- shapes, by supersampling: inside(x8, y8) in 1/8 pixels from the box's corner ---------------- */

typedef int (*ui_inside_fn)(int x8, int y8, const void *ctx);

static void
ui_shape(int x, int y, int w, int h, ui_inside_fn inside, const void *ctx, uint32_t color, uint32_t bg)
{
	for (int py = 0; py < h; py++) {
		for (int px = 0; px < w; px++) {
			int n = 0;
			for (int sy = 0; sy < 4; sy++) {
				for (int sx = 0; sx < 4; sx++) {
					n += inside(px * 8 + 2 * sx + 1, py * 8 + 2 * sy + 1, ctx) != 0;
				}
			}
			if (n != 0) {
				ui_px(x + px, y + py, ui_mix(bg, color, (uint32_t)n * 255 / 16));
			}
		}
	}
}

/* A rounded rectangle: the straight parts filled, only the four corners supersampled. */
static void
ui_round_rect(int x, int y, int w, int h, int r, uint32_t color, uint32_t bg)
{
	if (r * 2 > h) {
		r = h / 2;
	}
	if (r * 2 > w) {
		r = w / 2;
	}
	ui_fill(x, y + r, w, h - 2 * r, color);
	ui_fill(x + r, y, w - 2 * r, r, color);
	ui_fill(x + r, y + h - r, w - 2 * r, r, color);
	for (int py = 0; py < r; py++) {
		for (int px = 0; px < r; px++) {
			int n = 0, r8 = r * 8;
			for (int sy = 0; sy < 4; sy++) {
				for (int sx = 0; sx < 4; sx++) {
					int dx = r8 - (px * 8 + 2 * sx + 1), dy = r8 - (py * 8 + 2 * sy + 1);
					n += dx * dx + dy * dy <= r8 * r8;
				}
			}
			if (n != 0) {
				uint32_t c = ui_mix(bg, color, (uint32_t)n * 255 / 16);
				ui_px(x + px, y + py, c);
				ui_px(x + w - 1 - px, y + py, c);
				ui_px(x + px, y + h - 1 - py, c);
				ui_px(x + w - 1 - px, y + h - 1 - py, c);
			}
		}
	}
}

/* A polygon (even-odd), its points in 1/8 pixels from the box's corner. */
struct ui_poly {
	int n;
	const int *xy;          /* x0, y0, x1, y1, ... */
};

static int
ui_poly_inside(int x8, int y8, const void *ctx)
{
	const struct ui_poly *p = ctx;
	int in = 0;

	for (int i = 0, j = p->n - 1; i < p->n; j = i++) {
		int xi = p->xy[2 * i], yi = p->xy[2 * i + 1], xj = p->xy[2 * j], yj = p->xy[2 * j + 1];
		if ((yi > y8) != (yj > y8)) {
			/* x of the edge at y8 > x8, without dividing: compare in the edge's own direction */
			int64_t lhs = (int64_t)(x8 - xi) * (yj - yi), rhs = (int64_t)(xj - xi) * (y8 - yi);
			if (yj > yi ? lhs < rhs : lhs > rhs) {
				in = !in;
			}
		}
	}
	return in;
}

/* ---- text ---------------------------------------------------------------------------------------- */

/* The next character of UTF-8 text, as an index into the font (or the one of '?'). */
static int
ui_next_glyph(const char **s)
{
	const uint8_t *p = (const uint8_t *)*s;
	uint32_t cp;

	if (p[0] < 0x80) {
		cp = p[0];
		*s += 1;
	} else if ((p[0] & 0xE0) == 0xC0 && p[1] != 0) {
		cp = (uint32_t)(p[0] & 0x1F) << 6 | (p[1] & 0x3F);
		*s += 2;
	} else if ((p[0] & 0xF0) == 0xE0 && p[1] != 0 && p[2] != 0) {
		cp = (uint32_t)(p[0] & 0x0F) << 12 | (uint32_t)(p[1] & 0x3F) << 6 | (p[2] & 0x3F);
		*s += 3;
	} else {
		cp = '?';
		*s += 1;
	}
	for (int i = 0; i < UI_FONT_GLYPHS; i++) {
		if (ui_font_codes[i] == cp) {
			return i;
		}
	}
	return '?' - 32;
}

static int
ui_text_width(const struct ui_font *f, const char *s)
{
	int w = 0;

	while (*s != 0) {
		w += f->glyph[ui_next_glyph(&s)].advance;
	}
	return w;
}

/* Text with its baseline at y; returns where it ends. */
static int
ui_text(int x, int y, const char *s, const struct ui_font *f, uint32_t color, uint32_t bg)
{
	while (*s != 0) {
		const struct ui_glyph *g = &f->glyph[ui_next_glyph(&s)];
		const uint8_t *d = f->data + g->offset;
		int pitch = (g->w + 1) / 2;

		for (int r = 0; r < g->h; r++) {
			for (int c = 0; c < g->w; c++) {
				uint32_t a = (d[r * pitch + c / 2] >> (c & 1 ? 0 : 4)) & 0xF;
				if (a != 0) {
					ui_px(x + g->x + c, y + g->y + r, ui_mix(bg, color, a * 17));
				}
			}
		}
		x += g->advance;
	}
	return x;
}

static void
ui_text_centered(int y, const char *s, const struct ui_font *f, uint32_t color, uint32_t bg)
{
	ui_text(((int)SCREEN.width - ui_text_width(f, s)) / 2, y, s, f, color, bg);
}

/* ---- the emblem: an orange tile with a white apple ------------------------------------- */

/* A rounded rectangle whose colour goes from `top` to `bottom`. */
static void
ui_round_rect_gradient(int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom, uint32_t bg)
{
	int r8 = r * 8;

	for (int py = 0; py < h; py++) {
		uint32_t color = ui_mix(top, bottom, (uint32_t)(py * 255 / (h > 1 ? h - 1 : 1)));
		int corner = py < r || py >= h - r;
		for (int px = 0; px < w; px++) {
			int n = 16;
			if (corner && (px < r || px >= w - r)) {
				int cx8 = px < r ? r8 : (w - r) * 8, cy8 = py < r ? r8 : (h - r) * 8;
				n = 0;
				for (int sy = 0; sy < 4; sy++) {
					for (int sx = 0; sx < 4; sx++) {
						int dx = px * 8 + 2 * sx + 1 - cx8, dy = py * 8 + 2 * sy + 1 - cy8;
						n += dx * dx + dy * dy <= r8 * r8;
					}
				}
			}
			if (n != 0) {
				ui_px(x + px, y + py, ui_mix(bg, color, (uint32_t)n * 255 / 16));
			}
		}
	}
}

/* The fruit on the emblem, in thousandths of the tile: a round apple with a stem and a leaf. */
static int
ui_fruit_inside(int x8, int y8, const void *ctx)
{
	int size8 = *(const int *)ctx;
	int64_t X = (int64_t)x8 * 1000 / size8, Y = (int64_t)y8 * 1000 / size8;
	int64_t dx, dy, u, v;

	/* the leaf: an ellipse along the rising diagonal (u along it, v across, both times sqrt 2) */
	dx = X - 610;
	dy = Y - 255;
	u = dx - dy;
	v = dx + dy;
	if (u * u * 40 * 40 + v * v * 105 * 105 <= 2LL * 105 * 105 * 40 * 40) {
		return 1;
	}
	/* the stem */
	if (X >= 484 && X <= 522 && Y >= 215 && Y <= 360) {
		return 1;
	}
	/* the body: an ellipse narrowing towards the bottom, a dimple at the top and at the bottom */
	int64_t d = Y > 560 ? Y - 560 : 0, rx = 320 - d * d * 11 / 10000, ry = 290;
	if ((X - 500) * (X - 500) * ry * ry + (Y - 610) * (Y - 610) * rx * rx >= rx * rx * ry * ry) {
		return 0;
	}
	if ((X - 500) * (X - 500) + (Y - 318) * (Y - 318) < 62 * 62) {
		return 0;
	}
	if ((X - 500) * (X - 500) + (Y - 918) * (Y - 918) < 44 * 44) {
		return 0;
	}
	return 1;
}

/* The emblem (HackiOS on a Xiaomi: a white apple on an orange tile), `size` pixels square, centred at (cx, cy). */
static void
ui_emblem(int cx, int cy, int size, uint32_t bg)
{
	int x = cx - size / 2, y = cy - size / 2, size8 = size * 8;

	ui_round_rect_gradient(x, y, size, size, size * 23 / 100, 0xFFFF9A3Cu, 0xFFFF6400u, bg);
	/* (its edge mixed with the tile's colour at the middle) */
	ui_shape(x, y, size, size, ui_fruit_inside, &size8, 0xFFFFFFFFu, ui_mix(0xFFFF9A3Cu, 0xFFFF6400u, 140));
	/* "MI" on the apple, in the tile's orange: the middle of its body is 610 thousandths down */
	{
		const struct ui_font *f = size >= 200 ? &UI_FONT_TITLE : &UI_FONT_ROW;
		int cap = f->ascent * 72 / 100;

		ui_text(cx - ui_text_width(f, "MI") / 2, y + size * 610 / 1000 + cap / 2, "MI", f, 0xFFFF6A00u, 0xFFFFFFFFu);
	}
}

/* ---- icons: a rounded tile in a colour, a white sign on it ------------------------------------- */

enum ui_icon { UI_ICON_PLAY, UI_ICON_TERMINAL, UI_ICON_RESTART, UI_ICON_RECOVERY, UI_ICON_FASTBOOT, UI_ICON_POWER };

struct ui_sign {
	int size8;              /* the tile, in 1/8 pixels */
	enum ui_icon icon;
};

/* in hundredths of the tile, from its centre */
static int
ui_sign_inside(int x8, int y8, const void *ctx)
{
	const struct ui_sign *s = ctx;
	int64_t X = (int64_t)(x8 - s->size8 / 2) * 100 / s->size8, Y = (int64_t)(y8 - s->size8 / 2) * 100 / s->size8;
	int64_t d2 = X * X + Y * Y;

	switch (s->icon) {
	case UI_ICON_RESTART:
		/* a ring open between twelve and about two o'clock, an arrow head at twelve pointing on */
		if (d2 >= 18 * 18 && d2 <= 26 * 26 && !(X >= 0 && Y < 0 && X * 10 < -Y * 13)) {
			return 1;
		}
		{
			int64_t t = Y + 22 < 0 ? -(Y + 22) : Y + 22;
			return X >= -2 && X <= 14 && t * 16 <= 10 * (14 - X);
		}
	case UI_ICON_POWER:
		/* a ring open at the top, a bar into the gap */
		if (d2 >= 19 * 19 && d2 <= 27 * 27 && !(Y < 0 && X > -13 && X < 13)) {
			return 1;
		}
		return X >= -4 && X <= 4 && Y >= -32 && Y <= -2;
	case UI_ICON_RECOVERY:
		/* a cross */
		return (X >= -7 && X <= 7 && Y >= -27 && Y <= 27) || (Y >= -7 && Y <= 7 && X >= -27 && X <= 27);
	default:
		return 0;
	}
}

static void
ui_icon(enum ui_icon icon, int x, int y, int size, uint32_t tile, uint32_t bg)
{
	ui_round_rect(x, y, size, size, size * 23 / 100, tile, bg);
	if (icon == UI_ICON_TERMINAL) {
		const char *t = ">_";
		ui_text(x + (size - ui_text_width(&UI_FONT_ROW, t)) / 2, y + size * 64 / 100, t, &UI_FONT_ROW, 0xFFFFFFFFu,
		    tile);
		return;
	}
	if (icon == UI_ICON_PLAY || icon == UI_ICON_FASTBOOT) {
		/* in hundredths of the tile */
		static const int play[] = { 36, 26, 36, 74, 76, 50 };
		static const int bolt[] = { 56, 14, 26, 56, 48, 56, 42, 86, 74, 42, 52, 42, 60, 14 };
		const int *pts = icon == UI_ICON_PLAY ? play : bolt;
		int n = icon == UI_ICON_PLAY ? 3 : 7;
		int xy[14];
		struct ui_poly poly = { n, xy };

		for (int i = 0; i < 2 * n; i++) {
			xy[i] = pts[i] * size * 8 / 100;
		}
		ui_shape(x, y, size, size, ui_poly_inside, &poly, 0xFFFFFFFFu, tile);
		return;
	}
	struct ui_sign sign = { size * 8, icon };
	ui_shape(x, y, size, size, ui_sign_inside, &sign, 0xFFFFFFFFu, tile);
}

#endif /* UI_H */
