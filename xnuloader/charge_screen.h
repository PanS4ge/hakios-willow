/*
 * Charging with iOS left off (willow). Plugging a charger into a phone that is off powers it on --
 * the PMIC's "USB charger insertion" -- and ABL then starts the boot partition as it would for the
 * power key (on Android, the kernel's charger mode takes it from there). Without this the loader
 * went straight on into iOS. Now it looks at why the phone came on, and when it was the charger
 * alone it shows the battery instead and waits:
 *
 *   power key held 1.5 s     on into the boot menu and iOS, as a start by the power key would
 *   charger unplugged (2 s)  the phone powers off again
 *   8 s without a key        the panel goes dark (the backlight's chip off, and black); a click of the power
 *                            key does the same at once, and another lights it again
 *
 * Why the phone came on: the PM6125's power-on block (slave 0, 0x800; Linux's qpnp-power-on.c),
 * PON_REASON1 -- bit 0 hard reset, 1 SMPL, 2 RTC alarm, 3 DC charger, 4 USB charger,
 * 5 PON1 (the other PMIC), 6 cable power, 7 power key -- and WARM_RESET_REASON1, not 0 when
 * this is a restart rather than a start from off. A block of the second generation (subtype 4 or 5,
 * both PMICs here) has them at 0xC0 and 0xC2, not at 0x08 and 0x0A: those were read until 2026-12-16
 * and said "3" at every start, so the charging screen never came. The PMI632 (slave 2), which has the charger, has
 * a power-on block of its own at 0x800 too, read for the log. A start counts as the charger's when
 * it is a cold one, a charger (or the other PMIC, if the PMI632 says charger) is among its reasons,
 * and the power key, a reset, SMPL and the RTC are not. Boot-arg charge_screen=0: never.
 *
 * Is the charger there: the PMI632's USBIN block (0x1300; Linux's qpnp-smb5, the device tree's
 * qcom,usb@1300), its interrupts' real-time status at 0x10, bit 4 "usbin-plugin". The power key:
 * the PM6125's PON_RT_STS (0x10), bit 0 KPDPWR_N. The backlight: a chip of its own on I2C
 * (see "the panel's backlight" below), put back as it was found before anything goes on. Everything else here is
 * read only.
 */
#ifndef CHARGE_SCREEN_H
#define CHARGE_SCREEN_H

#define PON_REASON1(gen2)         ((gen2) ? 0xC0 : 0x08)
#define PON_WARM_RESET_REASON1(gen2) ((gen2) ? 0xC2 : 0x0A)
#define PON_POFF_REASON1(gen2)    ((gen2) ? 0xC5 : 0x0C)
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
/* the backlight's chip, a KTD3137, on the pins 4 and 5 by hand (as xnu/files/bsd/dev/redwood_battery.c reaches it) */
#define KTD_TLMM                  0x00500000ull   /* the west tile */
#define KTD_SDA                   4
#define KTD_SCL                   5
#define KTD_ADDRESS               0x36
#define KTD_ID                    0x18
#define KTD_REG_ID                0x00
#define KTD_REG_MODE              0x02
#define KTD_REG_LEVEL_LOW         0x04            /* brightness [2:0] */
#define KTD_REG_LEVEL_HIGH        0x05            /* [10:3]; its write latches both */
#define KTD_MODE_OFF              0x98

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
#define CHARGE_DARK_MS            8000          /* the panel goes dark by itself after that long */
#define CHARGE_CLICK_MS           700           /* the power key let go sooner: a click, which hides the battery or shows it */
#define CHARGE_UNPLUGGED_MS       2000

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
	uint8_t on = 0, warm = 0, off = 0, on2 = 0, warm2 = 0, usb = 0, subtype = 0, subtype2 = 0;
	int read, charger, gen2, gen2_2;

	if (PLAT != &platform_willow) {
		return 0;
	}
	read = spmi_read8(PON_PERIPHERAL, PON_SUBTYPE, &subtype);
	spmi_read8(PMI632_PON, PON_SUBTYPE, &subtype2);
	gen2 = subtype == 4 || subtype == 5;
	gen2_2 = subtype2 == 4 || subtype2 == 5;
	read = read && spmi_read8(PON_PERIPHERAL, PON_REASON1(gen2), &on) &&
	    spmi_read8(PON_PERIPHERAL, PON_WARM_RESET_REASON1(gen2), &warm);
	spmi_read8(PON_PERIPHERAL, PON_POFF_REASON1(gen2), &off);
	spmi_read8(PMI632_PON, PON_REASON1(gen2_2), &on2);
	spmi_read8(PMI632_PON, PON_WARM_RESET_REASON1(gen2_2), &warm2);
	spmi_read8(PMI632_USBIN, USBIN_INT_RT_STS, &usb);
	charger = read && warm == 0 &&
	    ((on & PON_ON_CHARGER) != 0 || ((on & PON_ON_PON1) != 0 && (on2 & PON_ON_CHARGER) != 0)) &&
	    (on & (PON_ON_KPD | PON_ON_HARD_RESET | PON_ON_SMPL | PON_ON_RTC)) == 0;
	print("power on: PM6125 (subtype %x) reason %x, warm reset %x, last off %x; PMI632 (%x) reason %x, warm reset %x; USB in %x "
	    "(status %x): %s\n", (uint64_t)subtype, (uint64_t)on, (uint64_t)warm, (uint64_t)off, (uint64_t)subtype2, (uint64_t)on2, (uint64_t)warm2,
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

/*
 * ---- the panel's backlight ----
 *
 * A KTD3137 on I2C. Its PWM input (the PM6125's LPG) is not in use under this UEFI: switching that off, as was
 * done here until 2026-12-16, changed nothing and the black panel went on glowing. So the chip itself is told, over its
 * own two pins, taken for a transfer and given back as found. Its brightness 0 and its mode off, both kept for later.
 */
static uint64_t
ktd_cfg_at(unsigned pin)
{
	return KTD_TLMM + 0x1000 * pin;
}

static void
ktd_wait(void)
{
	uint64_t until = READ_SYSREG(CNTVCT_EL0) + READ_SYSREG(CNTFRQ_EL0) / 200000;    /* 5 us: 100 kHz at most */

	while (READ_SYSREG(CNTVCT_EL0) < until) {
	}
}

static void
ktd_line(unsigned pin, int high)
{
	mmio_wr(ktd_cfg_at(pin) + 4, 0);
	mmio_wr(ktd_cfg_at(pin), 3u | (high ? 0 : 1u << 9));    /* pulled up; low by driving it */
}

static int
ktd_level(unsigned pin)
{
	return mmio_rd(ktd_cfg_at(pin) + 4) & 1;
}

static void
ktd_start(void)
{
	ktd_line(KTD_SDA, 1);
	ktd_line(KTD_SCL, 1);
	ktd_wait();
	ktd_line(KTD_SDA, 0);
	ktd_wait();
	ktd_line(KTD_SCL, 0);
	ktd_wait();
}

static int
ktd_bit(int out)
{
	int in;

	ktd_line(KTD_SDA, out);
	ktd_wait();
	ktd_line(KTD_SCL, 1);
	for (int i = 0; !ktd_level(KTD_SCL) && i < 100; i++) {
		ktd_wait();
	}
	ktd_wait();
	in = ktd_level(KTD_SDA);
	ktd_line(KTD_SCL, 0);
	return in;
}

static int
ktd_byte_out(uint8_t byte)
{
	for (int bit = 7; bit >= 0; bit--) {
		ktd_bit((byte >> bit) & 1);
	}
	return !ktd_bit(1);
}

/* One register written (value 0 to 255) or read (value -1): what was read, or the value written; -1: no answer. */
static int
ktd_register(uint8_t reg, int value)
{
	uint32_t cfg[2] = { mmio_rd(ktd_cfg_at(KTD_SDA)), mmio_rd(ktd_cfg_at(KTD_SCL)) };
	uint32_t io[2] = { mmio_rd(ktd_cfg_at(KTD_SDA) + 4), mmio_rd(ktd_cfg_at(KTD_SCL) + 4) };
	int answer = -1;

	ktd_line(KTD_SDA, 1);
	ktd_line(KTD_SCL, 1);
	ktd_wait();
	if (ktd_level(KTD_SDA) && ktd_level(KTD_SCL)) {
		ktd_start();
		if (ktd_byte_out(KTD_ADDRESS << 1) && ktd_byte_out(reg)) {
			if (value >= 0) {
				answer = ktd_byte_out((uint8_t)value) ? value : -1;
			} else {
				ktd_start();
				if (ktd_byte_out(KTD_ADDRESS << 1 | 1)) {
					answer = 0;
					for (int bit = 7; bit >= 0; bit--) {
						answer = answer << 1 | ktd_bit(1);
					}
					ktd_bit(1);
				}
			}
		}
		ktd_line(KTD_SDA, 0);
		ktd_wait();
		ktd_line(KTD_SCL, 1);
		ktd_wait();
		ktd_line(KTD_SDA, 1);
		ktd_wait();
	}
	mmio_wr(ktd_cfg_at(KTD_SDA) + 4, io[0] & 2);
	mmio_wr(ktd_cfg_at(KTD_SCL) + 4, io[1] & 2);
	mmio_wr(ktd_cfg_at(KTD_SDA), cfg[0]);
	mmio_wr(ktd_cfg_at(KTD_SCL), cfg[1]);
	return answer;
}

/* Whether the firmware's page tables have the two pins' registers, as a device (asked of the processor: AT, PAR_EL1). */
static int
ktd_reachable(void)
{
	for (unsigned pin = KTD_SDA; pin <= KTD_SCL; pin++) {
		uint64_t daif = READ_SYSREG(DAIF), par;

		__asm__ volatile ("msr DAIFSet, #2\n  at s1e1w, %0\n  isb" :: "r" (ktd_cfg_at(pin)));
		par = READ_SYSREG(PAR_EL1);
		__asm__ volatile ("msr DAIF, %0" :: "r" (daif));
		if ((par & 1) || ((par >> 56) & 0xf0) != 0 || (par & 0xfffffff000ull) != ktd_cfg_at(pin)) {
			print("charging: the pin %u's registers cannot be reached (PAR %x): the panel is only made black\n",
			    (uint64_t)pin, par);
			return 0;
		}
	}
	return 1;
}

/* The backlight: on 1 as it was found, on 0 dark. 1 when that took. */
static int
charge_backlight(int on)
{
	static int there = -1, dark, mode, low, high;
	int took;

	if (there < 0) {
		int id = ktd_reachable() ? ktd_register(KTD_REG_ID, -1) : -1;

		there = id == KTD_ID;
		print("charging: the backlight's chip: id %x%s\n", (uint64_t)(uint32_t)id, there ? "" : ": not the KTD3137: never written");
	}
	if (!there || dark == !on) {
		return there;
	}
	if (!on) {
		mode = ktd_register(KTD_REG_MODE, -1);
		low = ktd_register(KTD_REG_LEVEL_LOW, -1);
		high = ktd_register(KTD_REG_LEVEL_HIGH, -1);
		if (mode < 0 || low < 0 || high < 0) {
			print("charging: the backlight's chip does not say how it is set: left on\n");
			return 0;
		}
		took = ktd_register(KTD_REG_LEVEL_LOW, 0) == 0 && ktd_register(KTD_REG_LEVEL_HIGH, 0) == 0;
		took = ktd_register(KTD_REG_MODE, KTD_MODE_OFF) >= 0 && took;
		dark = 1;
		return took && ktd_register(KTD_REG_LEVEL_HIGH, -1) == 0;
	}
	for (int i = 0; i < 3; i++) {                   /* (a light that stays off would look like a dead phone) */
		took = ktd_register(KTD_REG_MODE, mode) >= 0;
		took = ktd_register(KTD_REG_LEVEL_LOW, low) >= 0 && took;
		took = ktd_register(KTD_REG_LEVEL_HIGH, high) >= 0 && took;
		if (took && ktd_register(KTD_REG_LEVEL_HIGH, -1) == high) {
			break;
		}
	}
	dark = 0;
	return took;
}

/*
 * Shows the battery until the power key is held (returns: on into the boot menu) or the charger goes (powers off). The
 * panel goes dark after CHARGE_DARK_MS or a click of the power key, and another click lights it.
 */
static void
charge_screen(void)
{
	uint64_t freq = READ_SYSREG(CNTFRQ_EL0), ms_ticks = freq / 1000, now = READ_SYSREG(CNTVCT_EL0);
	uint64_t lit_at = now, held_since = 0, unplugged_since = 0, drawn_at = 0;
	struct qg_reading qg = { 0, 0, -1, -1, 0 };
	int have = 0, lit = 1, phase = 0, said_dark = 0, hold_drawn = 0, lit_before_key = 1, hide = 0, quiet = screen_quiet;

	if (ms_ticks == 0) {
		ms_ticks = 1;
	}
	/* (what is said here goes into the log only: two lines of it stood on the black screen, 2026-12-16) */
	screen_quiet = 1;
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
			if (held_since == 0) {
				lit_before_key = lit;
			}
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
				screen_quiet = quiet;
				return;
			}
		} else {
			hide = held_since != 0 && lit && lit_before_key && (now - held_since) / ms_ticks < CHARGE_CLICK_MS;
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

		if (lit && (hide || (now - lit_at) / ms_ticks >= CHARGE_DARK_MS)) {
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
