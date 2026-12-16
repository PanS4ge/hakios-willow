/*
 * Charging with iOS left off (willow). Plugging a charger into a phone that is off powers it on --
 * the PMIC's "USB charger insertion" -- and ABL then starts the boot partition as it would for the
 * power key (on Android, the kernel's charger mode takes it from there). Without this the loader
 * went straight on into iOS. Now it looks at why the phone came on, and when it was the charger
 * alone it shows the battery instead and waits:
 *
 *   power key held 1.5 s     on into the boot menu and iOS, as a start by the power key would
 *   charger unplugged (2 s)  the phone powers off again
 *   30 s without a key       the panel goes dark (the backlight's PWM off, and black); the power
 *                            key lights it again
 *
 * Why the phone came on: the PM6125's power-on block (slave 0, 0x800; Linux's qpnp-power-on.c),
 * PON_REASON1 at 0x08 -- bit 0 hard reset, 1 SMPL, 2 RTC alarm, 3 DC charger, 4 USB charger,
 * 5 PON1 (the other PMIC), 6 cable power, 7 power key -- and WARM_RESET_REASON1 at 0x0A, not 0 when
 * this is a restart rather than a start from off. The PMI632 (slave 2), which has the charger, has
 * a power-on block of its own at 0x800 too, read for the log. A start counts as the charger's when
 * it is a cold one, a charger (or the other PMIC, if the PMI632 says charger) is among its reasons,
 * and the power key, a reset, SMPL and the RTC are not. Boot-arg charge_screen=0: never.
 *
 * Is the charger there: the PMI632's USBIN block (0x1300; Linux's qpnp-smb5, the device tree's
 * qcom,usb@1300), its interrupts' real-time status at 0x10, bit 4 "usbin-plugin". The power key:
 * the PM6125's PON_RT_STS (0x10), bit 0 KPDPWR_N. The backlight: the panel's PWM is the PM6125's
 * LPG on slave 1 (qcom,pwms@b300 of pm6125@1; Linux's pwm-qti-lpg.c), ENABLE_CONTROL at 0x46, bit 7
 * its output -- written only when the arbiter says that channel is ours, and put back as it was
 * found before anything goes on. Everything else here is read only.
 */
#ifndef CHARGE_SCREEN_H
#define CHARGE_SCREEN_H

#define PON_REASON1               0x08
#define PON_WARM_RESET_REASON1    0x0A
#define PON_POFF_REASON1          0x0C
#define PON_RT_STS                0x10
#define PON_ON_HARD_RESET         0x01
#define PON_ON_SMPL               0x02
#define PON_ON_RTC                0x04
#define PON_ON_DC                 0x08
#define PON_ON_USB                0x10
#define PON_ON_PON1               0x20
#define PON_ON_CBL                0x40
#define PON_ON_KPD                0x80
#define PON_ON_CHARGER            (PON_ON_DC | PON_ON_USB | PON_ON_CBL)
#define PON_RT_KPDPWR             0x01
#define PMI632_PON                0x208
#define PMI632_USBIN              0x213
#define USBIN_INT_RT_STS          0x10
#define USBIN_RT_PLUGIN           0x10
#define BACKLIGHT_LPG             0x1b3
#define LPG_ENABLE_CONTROL        0x46
#define LPG_OUTPUT_EN             0x80

#define CHARGE_BG                 0xFF000000u
#define CHARGE_OUTLINE            0xFFD1D1D6u
#define CHARGE_GREEN              0xFF30D158u
#define CHARGE_GREEN_LIGHT        0xFF7DE89Bu
#define CHARGE_RED                0xFFFF453Au
#define CHARGE_BODY_W             600
#define CHARGE_BODY_H             280
#define CHARGE_BODY_R             60
#define CHARGE_RING               12
#define CHARGE_INSET              28
#define CHARGE_BODY_X             ((1080 - CHARGE_BODY_W) / 2 - 20)
#define CHARGE_BODY_Y             1000
#define CHARGE_PERCENT_Y          880             /* baselines */
#define CHARGE_STATUS_Y           1420
#define CHARGE_HINT_Y             2120
#define CHARGE_HOLD_Y             2180
#define CHARGE_HOLD_W             520
#define CHARGE_HOLD_MS            1500
#define CHARGE_DARK_MS            30000
#define CHARGE_UNPLUGGED_MS       2000

/* Peripheral `ppid`'s own channel (writes), when the arbiter says it is this system's; 0 if not. */
static uint64_t
spmi_writer(uint32_t ppid)
{
	uint32_t version = mmio_rd(SPMI_CORE), channels;

	if (version < 0x50000000u || version >= 0x70000000u) {
		return 0;
	}
	channels = mmio_rd(SPMI_CORE + 0x004) & 0x7ff;
	if (channels > 512) {
		channels = 512;
	}
	for (uint32_t n = 0; n < channels; n++) {
		uint32_t map = mmio_rd(SPMI_CORE + 0x900 + 4 * n);

		if (map != 0 && ((map >> 8) & 0xfff) == ppid && (mmio_rd(SPMI_CNFG + 0x700 + 4 * n) & 7) == 0) {
			return SPMI_CHNLS + 0x10000ULL * n;
		}
	}
	return 0;
}

/* Write one register and read it back: 1 when it holds the value. */
static int
spmi_write8(uint32_t ppid, uint8_t reg, uint8_t value)
{
	uint64_t writer = spmi_writer(ppid);
	uint8_t back = 0;

	return writer != 0 && spmi_transfer(writer, SPMI_OP_WRITE | (uint32_t)reg << 4, value, NULL) == NULL &&
	       spmi_read8(ppid, reg, &back) && back == value;
}

/* `word` alone among the command line's words. */
static int
charge_cmdline_has(const char *cmdline, const char *word)
{
	uint32_t n = 0;

	while (word[n] != 0) {
		n++;
	}
	for (const char *c = cmdline; c != NULL && *c != 0; c++) {
		if ((c == cmdline || c[-1] == ' ') && starts_with(c, word) && (c[n] == 0 || c[n] == ' ')) {
			return 1;
		}
	}
	return 0;
}

/* Did the charger alone power the phone on? (Says why in the log either way.) */
static int
charge_started_by_charger(const char *cmdline)
{
	uint8_t on = 0, warm = 0, off = 0, on2 = 0, warm2 = 0, usb = 0;
	int read, charger;

	if (PLAT != &platform_willow) {
		return 0;
	}
	read = spmi_read8(PON_PERIPHERAL, PON_REASON1, &on) && spmi_read8(PON_PERIPHERAL, PON_WARM_RESET_REASON1, &warm);
	spmi_read8(PON_PERIPHERAL, PON_POFF_REASON1, &off);
	spmi_read8(PMI632_PON, PON_REASON1, &on2);
	spmi_read8(PMI632_PON, PON_WARM_RESET_REASON1, &warm2);
	spmi_read8(PMI632_USBIN, USBIN_INT_RT_STS, &usb);
	charger = read && warm == 0 &&
	    ((on & PON_ON_CHARGER) != 0 || ((on & PON_ON_PON1) != 0 && (on2 & PON_ON_CHARGER) != 0)) &&
	    (on & (PON_ON_KPD | PON_ON_HARD_RESET | PON_ON_SMPL | PON_ON_RTC)) == 0;
	print("power on: PM6125 reason %x, warm reset %x, last off %x; PMI632 reason %x, warm reset %x; USB in %x "
	    "(status %x): %s\n", (uint64_t)on, (uint64_t)warm, (uint64_t)off, (uint64_t)on2, (uint64_t)warm2,
	    (uint64_t)((usb & USBIN_RT_PLUGIN) != 0), (uint64_t)usb,
	    !read ? "not read, a start as any other" :
	    !charger ? "a start as any other" :
	    charge_cmdline_has(cmdline, "charge_screen=0") ? "the charger's, but charge_screen=0: on into iOS" :
	    "the charger's: the battery is shown, iOS stays off");
	return charger && !charge_cmdline_has(cmdline, "charge_screen=0");
}

static void
charge_flush_rows(int y, int h)
{
	if (y < 0) {
		h += y;
		y = 0;
	}
	if (h > 0 && y + h <= (int)SCREEN.height) {
		clean_dcache(SCREEN.base + (uint64_t)y * SCREEN.stride, SCREEN.base + (uint64_t)(y + h) * SCREEN.stride);
	}
}

/* A line of text centred at baseline y, over a cleared band. */
static void
charge_line(int y, const char *s, const struct ui_font *f, uint32_t color)
{
	ui_fill(0, y - f->ascent - 6, (int)SCREEN.width, f->ascent + f->descent + 12, CHARGE_BG);
	if (s != NULL) {
		ui_text_centered(y, s, f, color, CHARGE_BG);
	}
	charge_flush_rows(y - f->ascent - 6, f->ascent + f->descent + 12);
}

/* The battery: its outline once, then the fill, with a lighter band at `phase` (0..15) moving through it. */
static void
charge_paint_battery(int percent, int phase, int outline)
{
	int x = CHARGE_BODY_X, y = CHARGE_BODY_Y, w = CHARGE_BODY_W, h = CHARGE_BODY_H;
	int fx = x + CHARGE_INSET, fy = y + CHARGE_INSET, fw = w - 2 * CHARGE_INSET, fh = h - 2 * CHARGE_INSET;
	int fr = CHARGE_BODY_R - CHARGE_INSET, filled;
	uint32_t color = percent >= 0 && percent < 20 ? CHARGE_RED : CHARGE_GREEN;

	if (outline) {
		ui_round_rect(x, y, w, h, CHARGE_BODY_R, CHARGE_OUTLINE, CHARGE_BG);
		ui_round_rect(x + CHARGE_RING, y + CHARGE_RING, w - 2 * CHARGE_RING, h - 2 * CHARGE_RING,
		    CHARGE_BODY_R - CHARGE_RING, CHARGE_BG, CHARGE_OUTLINE);
		ui_round_rect(x + w + 10, y + h / 2 - 55, 30, 110, 15, CHARGE_OUTLINE, CHARGE_BG);
	} else {
		ui_fill(fx, fy, fw, fh, CHARGE_BG);
	}
	filled = percent < 0 ? 0 : fw * percent / 100;
	if (filled > 0 && filled < 2 * fr) {
		filled = 2 * fr;
	}
	if (filled > 0) {
		ui_round_rect(fx, fy, filled, fh, fr, color, CHARGE_BG);
		/* the band: kept off the fill's rounded ends */
		int lo = fx + fr, hi = fx + filled - fr, band = 70, at = lo + (hi - lo + band) * phase / 16 - band;

		if (hi - lo > band) {
			int b0 = at < lo ? lo : at, b1 = at + band > hi ? hi : at + band;

			if (b1 > b0) {
				ui_fill(b0, fy, b1 - b0, fh, percent < 20 ? 0xFFFF8A80u : CHARGE_GREEN_LIGHT);
			}
		}
	}
	charge_flush_rows(y, h);
}

static void
charge_paint_text(int percent, const struct qg_reading *qg, int have)
{
	char text[16];
	int n = 0;

	if (percent >= 0) {
		if (percent >= 100) {
			text[n++] = '1';
		}
		if (percent >= 10) {
			text[n++] = (char)('0' + (percent / 10) % 10);
		}
		text[n++] = (char)('0' + percent % 10);
		text[n++] = '%';
	}
	text[n] = 0;
	charge_line(CHARGE_PERCENT_Y, n > 0 ? text : NULL, &UI_FONT_TITLE, MENU_TEXT);
	charge_line(CHARGE_STATUS_Y, !have ? TR("Charging", "Ładowanie") : qg->ibat_ma < -10 ? TR("Charging…", "Ładowanie…") :
	    percent >= 98 ? TR("Charged", "Naładowano") : qg->ibat_ma > 20 ? TR("Too little power: running down", "Za mało prądu: rozładowuje się") :
	    TR("Connected to power", "Podłączono do zasilania"), &UI_FONT_ROW, MENU_TEXT);
}

static void
charge_paint_all(int percent, const struct qg_reading *qg, int have, int phase)
{
	ui_fill(0, 0, (int)SCREEN.width, (int)SCREEN.height, CHARGE_BG);
	charge_flush_rows(0, (int)SCREEN.height);
	charge_paint_battery(percent, phase, 1);
	charge_paint_text(percent, qg, have);
	charge_line(CHARGE_HINT_Y, TR("Hold the power button to start iOS", "Przytrzymaj przycisk zasilania, aby uruchomić iOS"), &UI_FONT_SMALL, MENU_TEXT_2);
}

/* The bar that fills while the power key is held (0 clears it). */
static void
charge_paint_hold(int permille)
{
	int x = ((int)SCREEN.width - CHARGE_HOLD_W) / 2;

	ui_fill(x - 10, CHARGE_HOLD_Y - 10, CHARGE_HOLD_W + 20, 30, CHARGE_BG);
	if (permille > 0) {
		ui_round_rect(x, CHARGE_HOLD_Y, CHARGE_HOLD_W, 10, 5, MENU_TRACK, CHARGE_BG);
		ui_round_rect(x, CHARGE_HOLD_Y, 10 + (CHARGE_HOLD_W - 10) * (permille > 1000 ? 1000 : permille) / 1000, 10, 5,
		    MENU_ACCENT, MENU_TRACK);
	}
	charge_flush_rows(CHARGE_HOLD_Y - 10, 30);
}

/* The panel's backlight: on 1 as it was found, on 0 its PWM output off. 1 when that took. */
static int charge_backlight_found = -1;

static int
charge_backlight(int on)
{
	uint8_t value = 0;

	if (charge_backlight_found < 0) {
		if (!spmi_read8(BACKLIGHT_LPG, LPG_ENABLE_CONTROL, &value)) {
			charge_backlight_found = 0x100;         /* not readable: never written */
			print("charging: the backlight's PWM cannot be read: the panel is only made black\n");
		} else {
			charge_backlight_found = value;
			print("charging: the backlight's PWM: enable control %x\n", (uint64_t)value);
		}
	}
	if (charge_backlight_found > 0xff || !(charge_backlight_found & LPG_OUTPUT_EN)) {
		return 0;
	}
	value = on ? (uint8_t)charge_backlight_found : (uint8_t)(charge_backlight_found & ~LPG_OUTPUT_EN);
	if (!spmi_write8(BACKLIGHT_LPG, LPG_ENABLE_CONTROL, value)) {
		print("charging: the backlight's PWM %s: not written (or not read back)\n", on ? "on" : "off");
		return 0;
	}
	return 1;
}

/* Shows the battery until the power key is held (returns: on into the boot menu) or the charger goes (powers off). */
static void
charge_screen(void)
{
	uint64_t freq = READ_SYSREG(CNTFRQ_EL0), ms_ticks = freq / 1000, now = READ_SYSREG(CNTVCT_EL0);
	uint64_t lit_at = now, held_since = 0, unplugged_since = 0, drawn_at = 0;
	struct qg_reading qg = { 0, 0, -1 };
	int have = 0, lit = 1, phase = 0, said_dark = 0, hold_drawn = 0;

	if (ms_ticks == 0) {
		ms_ticks = 1;
	}
	have = qg_poll(&qg);
	charge_paint_all(have ? qg.soc_percent : -1, &qg, have, 0);
	flush_log();
	for (;;) {
		uint8_t pon = 0, usb = 0;
		int key, plugged;

		now = READ_SYSREG(CNTVCT_EL0);
		key = spmi_read8(PON_PERIPHERAL, PON_RT_STS, &pon) && (pon & PON_RT_KPDPWR) != 0;
		/* (when it cannot be read, as if it were there: never powered off for a read that failed) */
		plugged = !spmi_read8(PMI632_USBIN, USBIN_INT_RT_STS, &usb) || (usb & USBIN_RT_PLUGIN) != 0;
		wdt_pet();

		if (key) {
			lit_at = now;
			if (!lit) {
				charge_backlight(1);
				lit = 1;
				have = qg_poll(&qg);
				charge_paint_all(have ? qg.soc_percent : -1, &qg, have, phase);
			}
			if (held_since == 0) {
				held_since = now;
			}
			int held_ms = (int)((now - held_since) / ms_ticks);

			charge_paint_hold(held_ms * 1000 / CHARGE_HOLD_MS);
			hold_drawn = 1;
			if (held_ms >= CHARGE_HOLD_MS) {
				print("charging: the power key held %d ms: on into the boot menu\n", (uint64_t)held_ms);
				charge_backlight(1);
				menu_paint_message(TR("Starting…", "Uruchamianie…"));
				BS->stall(600000);
				return;
			}
		} else {
			held_since = 0;
			if (hold_drawn) {
				charge_paint_hold(0);
				hold_drawn = 0;
			}
		}

		if (!plugged) {
			if (unplugged_since == 0) {
				unplugged_since = now;
			} else if ((now - unplugged_since) / ms_ticks >= CHARGE_UNPLUGGED_MS) {
				print("charging: the charger is gone (USB in status %x): powering off\n", (uint64_t)usb);
				charge_backlight(1);
				menu_paint_message(TR("Charger unplugged – powering off…", "Ładowarka odłączona – wyłączanie…"));
				BS->stall(1500000);
				qcom_poweroff();
			}
		} else {
			unplugged_since = 0;
		}

		if (lit && (now - lit_at) / ms_ticks >= CHARGE_DARK_MS) {
			int took = charge_backlight(0);

			ui_fill(0, 0, (int)SCREEN.width, (int)SCREEN.height, CHARGE_BG);
			charge_flush_rows(0, (int)SCREEN.height);
			if (!said_dark++) {
				print("charging: the panel dark (%s)\n", took ? "its backlight off too" : "black only");
				flush_log();
			}
			lit = 0;
		}
		if (lit && (now - drawn_at) / ms_ticks >= 150) {
			phase = (phase + 1) % 16;
			if (phase == 0) {
				have = qg_poll(&qg);
				charge_paint_text(have ? qg.soc_percent : -1, &qg, have);
			}
			charge_paint_battery(have ? qg.soc_percent : -1, phase, 0);
			drawn_at = now;
		}
		BS->stall(30000);
	}
}

#endif /* CHARGE_SCREEN_H */
