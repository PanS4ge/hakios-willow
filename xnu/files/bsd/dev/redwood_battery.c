/*
 * Battery monitor for Xiaomi redwood (POCO X5 Pro).
 *
 * Redwood selects PM7325B and qcom,battery-charger over PMIC GLINK/ADSP, not
 * the local PM7250B/QG layout.  The resident UEFI contains the matching
 * Qualcomm charger drivers.  xnuloader owns that firmware context on core 0,
 * polls it, and publishes a read-only cache; XNU only consumes that cache.
 * Charger limits and JEITA protection therefore remain firmware-owned.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>
#include <sys/sysctl.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <miscfs/devfs/devfs.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

#define LOADER_BATTERY_MAGIC            0x2154544142574452ULL
#define LOADER_BATTERY_VERSION          1
#define LOADER_BATTERY_VALID            (1u << 0)
#define LOADER_BATTERY_PRESENT          (1u << 1)
#define LOADER_BATTERY_CHARGER_PRESENT  (1u << 2)
#define LOADER_BATTERY_VOLTAGE_VALID    (1u << 3)
#define LOADER_BATTERY_CHARGING         (1u << 4)
#define LOADER_BATTERY_SOC_ESTIMATED    (1u << 5)
#define LOADER_PAGE_SIZE                0x4000UL

struct loader_battery {
	uint64_t magic;
	uint32_t version, size;
	volatile uint32_t sequence;
	uint32_t flags;
	int32_t soc_percent, voltage_mv, current_ma, temperature_c;
	uint32_t charger_action, polls, failures, reserved;
	/* willow: the PMI632's own gauge, from a loader of 2026-12-16 or later (`size' says whether it is there) */
	uint32_t gauge_valid;
	int32_t gauge_current_ma;       /* out of the battery; below 0 while it takes charge */
	int32_t gauge_charge_uah, gauge_full_uah, gauge_ocv_mv;
};
#define LOADER_BATTERY_SIZE_1   __offsetof(struct loader_battery, gauge_valid)

extern void RedwoodBatteryReport(const void *state, unsigned size);     /* iokit/Kernel/RedwoodBattery.cpp */

static volatile struct loader_battery *shared_battery;
static int battery_soc_percent = -1, battery_voltage_mv = -1, battery_current_ma;
static int battery_temperature_c = -273, battery_present, battery_charger_present;
static int battery_charging, battery_soc_estimated, battery_charger_action = -1;
static uint64_t battery_updates, battery_failures;

/* for others in the kernel (the flashlight's thermal guard): -273 while it is not known */
int
redwood_battery_temperature(void)
{
	return battery_temperature_c;
}

SYSCTL_NODE(_kern, OID_AUTO, redwood, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "redwood phone bits");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_soc, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_soc_percent, 0, "battery state of charge, 0..100 percent, or -1 if unknown");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_voltage_mv, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_voltage_mv, 0, "battery voltage in millivolts, or -1 if unknown");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_current_ma, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_current_ma, 0, "battery current reported by Qualcomm firmware, in milliamps");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_temperature_c, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_temperature_c, 0, "battery temperature reported by Qualcomm firmware, in Celsius");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_present, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_present, 0, "1 if Qualcomm firmware reports a battery");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_charger_present, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_charger_present, 0, "1 if Qualcomm firmware reports an attached charger");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_charging, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_charging, 0, "1 while an attached charger is charging a non-full battery");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_soc_estimated, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_soc_estimated, 0, "1 only when SOC had to be estimated from voltage");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_charger_action, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_charger_action, 0, "last Qualcomm charger action, for diagnostics");
static unsigned int battery_charger_regs;
SYSCTL_UINT(_kern_redwood, OID_AUTO, battery_charger_regs, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_charger_regs, 0, "the PMI632 charger as the loader reads it: [7:0] USBIN status (bit 4 plugged), "
    "[15:8] input limit in force (AICL, 50 mA), [23:16] charger state, [31:24] input limit (50 mA)");

static bool
battery_snapshot(struct loader_battery *out)
{
	uint32_t before, after;

	for (unsigned retry = 0; retry < 4; retry++) {
		before = shared_battery->sequence;
		if (before & 1) continue;
		__asm__ volatile ("dmb ishld" ::: "memory");
		uint32_t size = shared_battery->size < sizeof(*out) ? shared_battery->size : sizeof(*out);

		bzero(out, sizeof(*out));
		memcpy(out, (const void *)(uintptr_t)shared_battery, size);
		__asm__ volatile ("dmb ishld" ::: "memory");
		after = shared_battery->sequence;
		if (before == after && !(after & 1)) return true;
	}
	return false;
}

static void willow_battery_count(const struct loader_battery *sample);

static void
battery_poll(void)
{
	struct loader_battery sample;

	if (!battery_snapshot(&sample) || sample.magic != LOADER_BATTERY_MAGIC ||
	    sample.version != LOADER_BATTERY_VERSION || sample.size < LOADER_BATTERY_SIZE_1 ||
	    !(sample.flags & LOADER_BATTERY_VALID) || sample.soc_percent < 0 || sample.soc_percent > 100) {
		battery_failures++;
		return;
	}
	battery_soc_percent = sample.soc_percent;
	battery_voltage_mv = (sample.flags & LOADER_BATTERY_VOLTAGE_VALID) ? sample.voltage_mv : -1;
	battery_current_ma = sample.current_ma;
	battery_temperature_c = sample.temperature_c;
	battery_present = (sample.flags & LOADER_BATTERY_PRESENT) != 0;
	battery_charger_present = (sample.flags & LOADER_BATTERY_CHARGER_PRESENT) != 0;
	battery_charging = (sample.flags & LOADER_BATTERY_CHARGING) != 0;
	battery_soc_estimated = (sample.flags & LOADER_BATTERY_SOC_ESTIMATED) != 0;
	battery_charger_action = (int)sample.charger_action;
	battery_charger_regs = sample.reserved;
	battery_updates++;
	willow_battery_count(&sample);
}

/*
 * What the audio DSP's battery manager says (bsd/dev/redwood_adsp.c, with adsp=1 unless battmgr=0):
 * the values that Android shows, from where Android takes them. They are kept here for the sysctls
 * and passed on to the power source that iOS reads (iokit/Kernel/RedwoodBattery.cpp).
 */
static int battery_full_uah, battery_design_uah, battery_cycles, battery_source_dsp;

SYSCTL_INT(_kern_redwood, OID_AUTO, battery_full_uah, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_full_uah, 0, "the battery's full charge as the fuel gauge has learnt it, in uAh (0 if unknown)");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_design_uah, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_design_uah, 0, "the battery's charge as designed, in uAh (0 if unknown)");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_cycles, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_cycles, 0, "the battery's charge cycles (0 if unknown)");
SYSCTL_INT(_kern_redwood, OID_AUTO, battery_from_dsp, CTLFLAG_RD | CTLFLAG_LOCKED,
    &battery_source_dsp, 0, "1 when the values come from the audio DSP's battery manager");


void
redwood_battery_report(const struct redwood_battery_state *b)
{
	int percent = (b->percent_hundredths + 50) / 100;

	battery_soc_percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
	battery_voltage_mv = b->voltage_uv / 1000;
	battery_current_ma = b->current_ua / 1000;
	battery_temperature_c = (b->temperature_hundredths + 50) / 100;
	battery_present = b->present != 0;
	battery_charger_present = b->external != 0;
	battery_charging = b->status == 1;      /* POWER_SUPPLY_STATUS_CHARGING */
	battery_soc_estimated = 0;
	battery_charger_action = b->status;
	if (b->full_uah > 0) {
		battery_full_uah = b->full_uah;
	}
	if (b->design_uah > 0) {
		battery_design_uah = b->design_uah;
	}
	if (b->cycles > 0) {
		battery_cycles = b->cycles;
	}
	battery_source_dsp = 1;
	battery_updates++;
	RedwoodBatteryReport(b, sizeof(*b));
}

/*
 * ---- willow: where the charge goes (2026-12-16) ----
 *
 * With every reading (5 s) the gauge's current is added up, apart for the screen on and off, since the
 * cable was pulled (or since the start); every five minutes a line goes into a history of two days. All of
 * it is read by the page Willow in iOS's Settings (userland/src/willow_settings.m):
 *
 *   kern.redwood.willow_battery_ma        out of the battery now (below 0: into it), averaged over a minute
 *   ..._mw                                the same in mW
 *   ..._charge_mah, ..._full_mah, ..._ocv_mv     as the loader's count has them
 *   ..._since_s                           how long on battery; 0 on a charger
 *   ..._lit_s, ..._lit_ma, ..._dark_s, ..._dark_ma       of that with the screen on and off: how long, and
 *                                         the average current
 *   ..._left_min                          how long it lasts at the last half hour's average (-1 not known)
 *   kern.redwood.willow_battery_history   struct battery_point, the oldest first
 *
 * And iOS itself: the readings make the power source RedwoodBattery (iokit/Kernel/RedwoodBattery.cpp), as
 * the DSP's do on the other phone, so that powerd, Settings > Battery, the battery's widget and Low Power
 * Mode know of a battery. It is told when something of it changes and else once a minute (five with the
 * screen off), not every 5 s: each time wakes powerd. Boot-arg willow_power_source=0: not told, as before.
 */
struct battery_point {
	uint32_t when;                  /* seconds since 1970 */
	int16_t ma;                     /* the average out of the battery since the point before */
	uint16_t mv;
	uint8_t percent, celsius;
	uint8_t lit;                    /* for how much of the time the screen was on, percent */
	uint8_t charger;
};
#define BATTERY_POINTS          576     /* of five minutes: 48 hours */
#define BATTERY_POINT_S         300

static struct battery_point battery_points[BATTERY_POINTS];
static uint32_t battery_point_count;
static int wb_ma, wb_mw, wb_charge_mah = -1, wb_full_mah = -1, wb_ocv_mv = -1, wb_since_s, wb_lit_s, wb_lit_ma, wb_dark_s,
    wb_dark_ma, wb_left_min = -1;

#define WB_INT(name, variable, text) \
	SYSCTL_INT(_kern_redwood, OID_AUTO, name, CTLFLAG_RD | CTLFLAG_LOCKED, &variable, 0, text)
WB_INT(willow_battery_ma, wb_ma, "out of the battery, mA, averaged over a minute (below 0: into it)");
WB_INT(willow_battery_mw, wb_mw, "the same in mW");
WB_INT(willow_battery_charge_mah, wb_charge_mah, "what is left in the battery, mAh (-1 not known)");
WB_INT(willow_battery_full_mah, wb_full_mah, "what a full battery holds, mAh (-1 not known)");
WB_INT(willow_battery_ocv_mv, wb_ocv_mv, "the cell's voltage without the drop across its resistance, mV");
WB_INT(willow_battery_since_s, wb_since_s, "seconds on battery since the cable was pulled (0: on a charger)");
WB_INT(willow_battery_lit_s, wb_lit_s, "... of them with the screen on");
WB_INT(willow_battery_lit_ma, wb_lit_ma, "... and the average current in those, mA");
WB_INT(willow_battery_dark_s, wb_dark_s, "... with the screen off");
WB_INT(willow_battery_dark_ma, wb_dark_ma, "... and the average current in those, mA");
WB_INT(willow_battery_left_min, wb_left_min, "minutes left at the last half hour's average current (-1 not known)");

static int
sysctl_battery_history SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	uint32_t count = battery_point_count, n = count < BATTERY_POINTS ? count : BATTERY_POINTS;
	uint32_t first = count - n;
	int error = 0;

	if (req->oldptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, NULL, (n + 1) * sizeof(battery_points[0]));
	}
	for (uint32_t i = 0; i < n && error == 0; i++) {
		error = SYSCTL_OUT(req, &battery_points[(first + i) % BATTERY_POINTS], sizeof(battery_points[0]));
	}
	return error;
}
SYSCTL_PROC(_kern_redwood, OID_AUTO, willow_battery_history, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_battery_history, "S,battery_point", "the battery over the last two days, a point every five minutes");

int willow_display_is_dark(void);

static void
willow_battery_tell_ios(const struct loader_battery *sample, uint64_t now_s, bool dark)
{
	static int last_percent = -1, last_external = -1, last_status = -1, wanted = -1;
	static uint64_t last_told;
	uint32_t state = (sample->reserved >> 16) & 7, aicl_ma = ((sample->reserved >> 8) & 0xff) * 50;
	struct redwood_battery_state b = { .size = sizeof(b) };

	if (wanted < 0) {
		uint32_t on = 1;

		PE_parse_boot_argn("willow_power_source", &on, sizeof(on));
		wanted = on != 0;
	}
	b.external = (sample->flags & LOADER_BATTERY_CHARGER_PRESENT) != 0;
	/* the PMI632's charger: 1 to 4 trickle, pre, full on, taper: charging; 5 done; 0, 6, 7 not */
	b.status = !b.external ? 2 : (state == 5 || sample->soc_percent >= 100) ? 4 : (state >= 1 && state <= 4) ? 1 : 3;
	if (!wanted || (sample->soc_percent == last_percent && b.external == last_external && b.status == last_status &&
	    now_s - last_told < (dark ? 300 : 60))) {
		return;
	}
	last_percent = sample->soc_percent;
	last_external = b.external;
	last_status = b.status;
	last_told = now_s;
	b.percent_hundredths = sample->soc_percent * 100;
	b.voltage_uv = battery_voltage_mv * 1000;
	b.current_ua = -(sample->gauge_valid ? sample->gauge_current_ma : sample->current_ma) * 1000;
	b.temperature_hundredths = sample->temperature_c * 100;
	b.present = (sample->flags & LOADER_BATTERY_PRESENT) != 0;
	if (sample->gauge_valid) {
		b.charge_uah = sample->gauge_charge_uah > 0 ? sample->gauge_charge_uah : 0;
		b.full_uah = sample->gauge_full_uah;
	}
	b.design_uah = 4000000;
	if (b.external) {
		b.usb_type = aicl_ma <= 500 ? 1 : 2;    /* a computer's port, or a charger: by what the input limit settled at */
		b.usb_voltage_uv = 5000000;
		b.usb_current_ua = (int32_t)aicl_ma * 1000;
	}
	RedwoodBatteryReport(&b, sizeof(b));
}

static void
willow_battery_count(const struct loader_battery *sample)
{
	static uint64_t last_us, lit_us, dark_us, since_us, point_us, point_lit_us;
	static int64_t lit_mas, dark_mas, point_mas;    /* mA x us, added up */
	static int64_t minute_x16, half_hour_x16;
	static bool counted, on_charger = true;
	uint64_t ns, now_us;
	bool dark = willow_display_is_dark() != 0, charger = (sample->flags & LOADER_BATTERY_CHARGER_PRESENT) != 0;
	int ma = sample->gauge_valid ? sample->gauge_current_ma : sample->current_ma;
	uint64_t passed;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	now_us = ns / 1000;
	if (!counted) {
		counted = true;
		last_us = point_us = since_us = now_us;
		minute_x16 = half_hour_x16 = (int64_t)ma * 16;
		on_charger = charger;
	}
	passed = now_us - last_us;
	last_us = now_us;
	if (charger != on_charger) {
		/* the cable in or out: the count begins again */
		on_charger = charger;
		lit_us = dark_us = 0;
		lit_mas = dark_mas = 0;
		since_us = now_us;
		half_hour_x16 = minute_x16 = (int64_t)ma * 16;
		passed = 0;
	}
	minute_x16 += ((int64_t)ma * 16 - minute_x16) / 12;             /* (12 readings of 5 s) */
	half_hour_x16 += ((int64_t)ma * 16 - half_hour_x16) * 2 / 360;  /* (with a minute's rounding lost: near enough) */
	if (dark) {
		dark_us += passed;
		dark_mas += (int64_t)passed * ma;
	} else {
		lit_us += passed;
		lit_mas += (int64_t)passed * ma;
		point_lit_us += passed;
	}
	point_mas += (int64_t)passed * ma;

	wb_ma = (int)(minute_x16 / 16);
	wb_mw = battery_voltage_mv > 0 ? (int)((int64_t)wb_ma * battery_voltage_mv / 1000) : 0;
	if (sample->gauge_valid) {
		wb_charge_mah = sample->gauge_charge_uah >= 0 ? sample->gauge_charge_uah / 1000 : -1;
		wb_full_mah = sample->gauge_full_uah / 1000;
		wb_ocv_mv = sample->gauge_ocv_mv;
	}
	wb_since_s = charger ? 0 : (int)((now_us - since_us) / 1000000);
	wb_lit_s = charger ? 0 : (int)(lit_us / 1000000);
	wb_dark_s = charger ? 0 : (int)(dark_us / 1000000);
	wb_lit_ma = lit_us > 0 ? (int)(lit_mas / (int64_t)lit_us) : 0;
	wb_dark_ma = dark_us > 0 ? (int)(dark_mas / (int64_t)dark_us) : 0;
	{
		int average = wb_since_s >= 300 ? (int)((lit_mas + dark_mas) / (int64_t)(lit_us + dark_us)) : 0;
		int recent = (int)(half_hour_x16 / 16);

		/* the last half hour's, held within a factor of three of the whole time's: a minute of a game is no forecast */
		if (average > 0) {
			recent = recent < average / 3 ? average / 3 : recent > average * 3 ? average * 3 : recent;
		}
		wb_left_min = !charger && average > 0 && recent > 0 && wb_charge_mah >= 0 ?
		    (int)((int64_t)wb_charge_mah * 60 / recent) : -1;
	}

	if (now_us - point_us >= BATTERY_POINT_S * 1000000ULL) {
		struct battery_point *point = &battery_points[battery_point_count % BATTERY_POINTS];
		uint64_t length = now_us - point_us;
		clock_sec_t seconds;
		clock_usec_t micro;
		int64_t average = point_mas / (int64_t)length;

		clock_get_calendar_microtime(&seconds, &micro);
		point->when = (uint32_t)seconds;
		point->ma = (int16_t)(average > 32767 ? 32767 : average < -32768 ? -32768 : average);
		point->mv = (uint16_t)(battery_voltage_mv > 0 ? battery_voltage_mv : 0);
		point->percent = (uint8_t)sample->soc_percent;
		point->celsius = (uint8_t)(sample->temperature_c > 0 ? sample->temperature_c : 0);
		point->lit = (uint8_t)(point_lit_us * 100 / length);
		point->charger = charger;
		battery_point_count++;
		point_us = now_us;
		point_mas = 0;
		point_lit_us = 0;
	}
	willow_battery_tell_ios(sample, now_us / 1000000, dark);
}

static void
battery_thread(__unused void *parameter, __unused wait_result_t result)
{
	for (unsigned tick = 0;; tick++) {
		battery_poll();
		if (tick % 12 == 0) {
			printf("battery: SOC=%d%%%s, V=%d mV, I=%d mA, T=%d C, battery=%d charger=%d charging=%d "
			    "action=%d regs=%08x (%llu reads, %llu failed)\n", battery_soc_percent,
			    battery_soc_estimated ? " (voltage estimate)" : "", battery_voltage_mv,
			    battery_current_ma, battery_temperature_c, battery_present, battery_charger_present,
			    battery_charging, battery_charger_action, battery_charger_regs, battery_updates, battery_failures);
		}
		delay_for_interval(5000, NSEC_PER_MSEC);
	}
}


static void willow_extras_start(void);      /* willow: the amplifier looked for, the vibrator (at the end) */

void
redwood_battery_init(void)
{
	uint32_t enabled = 0;
	uint64_t shared_pa = 0;
	vm_offset_t page;
	thread_t thread;

	willow_extras_start();
	if (!PE_parse_boot_argn("battery", &enabled, sizeof(enabled)) || !enabled) return;
	if (!PE_parse_boot_argn("battery_shared_pa", &shared_pa, sizeof(shared_pa)) || shared_pa == 0) {
		printf("battery: xnuloader did not provide battery_shared_pa\n");
		return;
	}
	page = ml_io_map((vm_offset_t)(shared_pa & ~(LOADER_PAGE_SIZE - 1)), LOADER_PAGE_SIZE);
	shared_battery = (volatile struct loader_battery *)(page + (shared_pa & (LOADER_PAGE_SIZE - 1)));
	if (shared_battery->magic != LOADER_BATTERY_MAGIC || shared_battery->version != LOADER_BATTERY_VERSION ||
	    shared_battery->size < LOADER_BATTERY_SIZE_1) {
		printf("battery: bad xnuloader cache at %#llx (magic %#llx version %u size %u)\n", shared_pa,
		    shared_battery->magic, shared_battery->version, shared_battery->size);
		return;
	}
	printf("battery: Qualcomm UEFI cache at pa %#llx; polling every 5 seconds\n", shared_pa);
	if (kernel_thread_start(battery_thread, NULL, &thread) == KERN_SUCCESS) thread_deallocate(thread);
}

/*
 * willow: this run's log for anybody who reads it (Settings > Willow > Logs): kern.redwood.willow_log, the same
 * text that the loader writes to the flash every 20 seconds.
 */
extern uint32_t willow_log_read(uint32_t at, char *out, uint32_t len);          /* osfmk/arm64/loader_return.c */

static int
sysctl_willow_log SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char piece[256];
	uint32_t at = 0, n;
	int error = 0;

	if (req->oldptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, NULL, 2u << 20);
	}
	while (error == 0 && (n = willow_log_read(at, piece, sizeof(piece))) != 0) {
		error = SYSCTL_OUT(req, piece, n);
		at += n;
	}
	return error;
}
SYSCTL_PROC(_kern_redwood, OID_AUTO, willow_log, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_willow_log, "S,log",
    "this run's log so far");

/* ---- willow: PMIC registers by hand, and the backlight ------------------------------------------- */

/*
 * With device=willow, through the PMIC arbiter (version 5, qcom,spmi@1c40000; the same layout as
 * redwood_torch.c and redwood_buttons.c use, and their lock):
 *
 *   kern.redwood.pmic_addr     a register, as 0xSSPPRR: slave, peripheral, register (0x01b344 is the
 *                              PM6125's LPG PWM value)
 *   kern.redwood.pmic_peek     the 8 registers from there on, the first in the lowest byte (reading only)
 *   kern.redwood.pmic_poke     one byte written there -- only to the backlight's PWM (PM6125, slave 1,
 *                              LPG 0xb300: value 0x44/0x45, enable 0x46, sync 0x47), read back
 *
 * The backlight is a KTD3137 on I2C (QUP 0 SE 1's pins, GPIO 4 SDA / GPIO 5 SCL, address 0x36; HWEN
 * from the PMI632's GPIO 6). Android drives it in PWM mode from that LPG, but under this UEFI the LPG
 * is not even set up (0x41 = 0, duty 0: run 86) and the light is on: the brightness is the chip's own
 * 11-bit register. So it is reached here the way redwood_camera.c reaches its sensors' buses: by hand,
 * the two pins taken for the length of a transaction and given back as found. Its registers (ginkgo
 * mainline's ktd3136.c): 0x00 the chip's id (0x18), 0x02 mode (0xc9 on with 20.2 mA full scale,
 * 0x98 off), 0x04 brightness [2:0], 0x05 brightness [10:3] (a write of 0x05 latches both), 0x06 PWM.
 *
 *   kern.redwood.backlight         the brightness, 0 to 2047 (0: dark); a write sets it. Boot-arg
 *                                  backlight_level=N sets it at backboardd's first request
 *   kern.redwood.ktd_reg / ktd_peek / ktd_poke   one register of the chip read, or written (0x02 to 0x06)
 *   kern.redwood.backlight_follow  1: iOS's display power requests (the framebuffer's selector 12)
 *                                  switch it -- off: brightness 0 and the chip's mode off (both
 *                                  kept), on: both back. Boot-arg backlight_follow=1; default 0
 *   kern.redwood.backlight_off_arg the request's first argument that means "off" (default 0)
 *   kern.redwood.display_power     the last request's first argument; display_power_requests how many
 */
#define WILLOW_ARB_CORE         0x01c40000UL
#define WILLOW_ARB_CNFG         0x01c0a000UL
#define WILLOW_ARB_OBSERVER     0x03e00000UL
#define WILLOW_ARB_CHNLS        0x01e00000UL
#define ARB_CHANNEL_MAP(n)      (0x900 + 4 * (n))
#define ARB_CHANNEL_OWNER(n)    (0x700 + 4 * (n))
#define CH_COMMAND              0x00
#define CH_STATUS               0x08
#define CH_WDATA0               0x10
#define CH_RDATA0               0x18
#define CH_RDATA1               0x1c
#define LPG_PPID                0x1b3
#define LPG_PWM_LSB             0x44
#define LPG_PWM_MSB             0x45
#define LPG_ENABLE              0x46
#define LPG_SYNC                0x47
#define VIB_PPID                0x357           /* willow: the PMI632's vibrator LDO (slave 3, 0x5700) */
#define VIB_STATUS1             0x08            /* bit 7: VREG_READY */
#define VIB_VSET_LB             0x40            /* millivolts & 0xff */
#define VIB_VSET_UB             0x41            /* millivolts >> 8 */
#define VIB_EN_CTL              0x46            /* bit 7: on */

static vm_offset_t pm_core, pm_cnfg, pm_observer;
static bool pm_ready, pm_broken;
static unsigned int pmic_addr = 0x01b344;
static int backlight_follow, backlight_off_arg, backlight_kept = -1;
static bool display_dark;                       /* switched off by a display power request (follow) */
static unsigned long long display_power_arg, display_power_requests;

static bool
pm_setup(void)
{
	char device[16] = "";

	if (pm_ready || pm_broken) {
		return pm_ready;
	}
	if (!PE_parse_boot_arg_str("device", device, sizeof(device)) || strcmp(device, "willow") != 0) {
		pm_broken = true;
		return false;
	}
	pm_core = ml_io_map(WILLOW_ARB_CORE, 0x1100);
	pm_cnfg = ml_io_map(WILLOW_ARB_CNFG, 0x1000);
	pm_observer = ml_io_map(WILLOW_ARB_OBSERVER, 0x10000);
	if ((*(volatile uint32_t *)pm_core & 0xf0000000u) != 0x50000000u) {
		printf("pmic: the arbiter is version %#x, not 5: no PMIC registers by hand\n", *(volatile uint32_t *)pm_core);
		pm_broken = true;
		return false;
	}
	pm_ready = true;
	return true;
}

/* the channel of peripheral `ppid' (slave << 8 | peripheral), -1 if none; whether we may write through it */
static int
pm_channel(uint32_t ppid, bool *writable)
{
	uint32_t channels = *(volatile uint32_t *)(pm_core + 4) & 0x7ff;

	for (uint32_t n = 0; n < channels && n < 512; n++) {
		if (((*(volatile uint32_t *)(pm_core + ARB_CHANNEL_MAP(n)) >> 8) & 0xfff) == ppid) {
			*writable = (*(volatile uint32_t *)(pm_cnfg + ARB_CHANNEL_OWNER(n)) & 7) == 0;
			return (int)n;
		}
	}
	return -1;
}

static int
pm_wait(vm_offset_t ch)
{
	uint64_t start = mach_absolute_time(), limit;
	uint32_t status;

	nanoseconds_to_absolutetime(2000 * NSEC_PER_USEC, &limit);
	do {
		status = *(volatile uint32_t *)(ch + CH_STATUS);
	} while (!(status & 1) && mach_absolute_time() - start < limit);
	return !(status & 1) ? ETIMEDOUT : (status & 0xe) ? EIO : 0;
}

static int
pm_read(uint32_t addr, uint8_t *bytes, uint32_t count)
{
	bool writable;
	int channel, error = EIO;
	uint32_t data[2] = { 0, 0 };
	vm_offset_t ch;

	if (!pm_setup() || count == 0 || count > 8) {
		return ENODEV;
	}
	if ((channel = pm_channel(addr >> 8, &writable)) < 0) {
		return ENOENT;
	}
	ch = pm_observer + 0x80UL * (uint32_t)channel;
	for (int tries = 0; tries < 3 && error != 0; tries++) {
		redwood_spmi_lock();
		*(volatile uint32_t *)(ch + CH_COMMAND) = (1u << 27) | (addr & 0xff) << 4 | (count - 1);
		error = pm_wait(ch);
		data[0] = *(volatile uint32_t *)(ch + CH_RDATA0);
		data[1] = count > 4 ? *(volatile uint32_t *)(ch + CH_RDATA1) : 0;
		redwood_spmi_unlock();
	}
	for (uint32_t i = 0; error == 0 && i < count; i++) {
		bytes[i] = (uint8_t)(data[i / 4] >> (8 * (i % 4)));
	}
	return error;
}

static int
pm_write(uint32_t addr, uint8_t value)
{
	static vm_offset_t windows[2];          /* the backlight's PWM, the vibrator: each one's write channel */
	vm_offset_t lpg_write;
	bool writable = false;
	int channel, error = EIO;
	uint8_t back = 0;
	uint8_t reg = addr & 0xff;
	unsigned which;

	if (!pm_setup()) {
		return ENODEV;
	}
	/* the backlight's PWM and (willow) the vibrator's voltage and switch, nothing else */
	if ((addr >> 8) == LPG_PPID && reg >= LPG_PWM_LSB && reg <= LPG_SYNC) {
		which = 0;
	} else if ((addr >> 8) == VIB_PPID && (reg == VIB_VSET_LB || reg == VIB_VSET_UB || reg == VIB_EN_CTL)) {
		which = 1;
	} else {
		return EPERM;
	}
	if ((channel = pm_channel(addr >> 8, &writable)) < 0) {
		return ENOENT;
	}
	if (!writable) {
		return EACCES;
	}
	if (windows[which] == 0) {
		windows[which] = ml_io_map(WILLOW_ARB_CHNLS + 0x10000UL * (uint32_t)channel, 0x1000);
	}
	lpg_write = windows[which];
	for (int tries = 0; tries < 3 && error != 0; tries++) {
		redwood_spmi_lock();
		*(volatile uint32_t *)(lpg_write + CH_WDATA0) = value;
		*(volatile uint32_t *)(lpg_write + CH_COMMAND) = (0u << 27) | (uint32_t)reg << 4;
		error = pm_wait(lpg_write);
		redwood_spmi_unlock();
	}
	if (error == 0 && !(which == 0 && reg == LPG_SYNC) && (error = pm_read(addr, &back, 1)) == 0 && back != value) {
		printf("pmic: %#x <- %#x, but it reads %#x\n", addr, value, back);
		error = EIO;
	}
	return error;
}

/* ---- the KTD3137, I2C by hand (as redwood_camera.c) ---- */

#define WILLOW_TLMM             0x00500000UL    /* the "west" tile, which has GPIO 4 and 5 */
#define KTD_SDA                 4
#define KTD_SCL                 5
#define KTD_ADDRESS             0x36
#define KTD_ID                  0x18
#define TLMM_CFG(n)             (tlmm + 0x1000UL * (n))         /* [1:0] pull, [5:2] function, [8:6] drive, [9] output */
#define TLMM_IO(n)              (tlmm + 0x1000UL * (n) + 4)     /* bit 0 in, bit 1 out */
#define TLMM_PULL_UP            3u
#define TLMM_OUTPUT             (1u << 9)

static vm_offset_t tlmm;
static unsigned bus_sda = KTD_SDA, bus_scl = KTD_SCL;   /* the pins of the transfer going on (willow: amplifiers too) */
static bool ktd_checked, ktd_there;
static unsigned int ktd_reg = 0x05;
static int backlight_mode_kept = -1;
static lck_grp_t *ktd_group;
static lck_mtx_t *ktd_lock;

static void
ktd_half_bit(void)
{
	uint64_t until;

	nanoseconds_to_absolutetime(5 * NSEC_PER_USEC, &until);         /* 100 kHz at most */
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
	}
}

static void
ktd_line(unsigned pin, bool high)
{
	*(volatile uint32_t *)TLMM_IO(pin) = 0;
	*(volatile uint32_t *)TLMM_CFG(pin) = TLMM_PULL_UP | (high ? 0 : TLMM_OUTPUT);
}

static bool
ktd_level(unsigned pin)
{
	return *(volatile uint32_t *)TLMM_IO(pin) & 1;
}

static void
ktd_start(void)
{
	ktd_line(bus_sda, true);
	ktd_line(bus_scl, true);
	ktd_half_bit();
	ktd_line(bus_sda, false);
	ktd_half_bit();
	ktd_line(bus_scl, false);
	ktd_half_bit();
}

static void
ktd_stop(void)
{
	ktd_line(bus_sda, false);
	ktd_half_bit();
	ktd_line(bus_scl, true);
	ktd_half_bit();
	ktd_line(bus_sda, true);
	ktd_half_bit();
}

static bool
ktd_bit(bool out)
{
	bool in;

	ktd_line(bus_sda, out);
	ktd_half_bit();
	ktd_line(bus_scl, true);
	for (unsigned stretched = 0; !ktd_level(bus_scl) && stretched < 100; stretched++) {
		ktd_half_bit();
	}
	ktd_half_bit();
	in = ktd_level(bus_sda);
	ktd_line(bus_scl, false);
	return in;
}

static bool
ktd_byte_out(uint8_t byte)
{
	for (int bit = 7; bit >= 0; bit--) {
		ktd_bit((byte >> bit) & 1);
	}
	return !ktd_bit(true);
}

static uint8_t
ktd_byte_in(bool more)
{
	uint8_t byte = 0;

	for (int bit = 7; bit >= 0; bit--) {
		byte = (uint8_t)(byte << 1 | ktd_bit(true));
	}
	ktd_bit(!more);
	return byte;
}

/* the pins' tile mapped and the bus's lock made, once (willow only) */
static bool
bus_setup(void)
{
	if (tlmm == 0) {
		char device[16] = "";

		if (!PE_parse_boot_arg_str("device", device, sizeof(device)) || strcmp(device, "willow") != 0) {
			return false;
		}
		tlmm = ml_io_map(WILLOW_TLMM, 0x100000);
		ktd_group = lck_grp_alloc_init("ktd3137", LCK_GRP_ATTR_NULL);
		ktd_lock = lck_mtx_alloc_init(ktd_group, LCK_ATTR_NULL);
	}
	return true;
}

/*
 * One transfer with the chip at `address' on the pins sda/scl (of the west tile): register `reg' read
 * (write NULL) or written; reg < 0: only whether the address is answered. 0 or an error. The pins are
 * taken and given back as found.
 */
static int
bus_transfer(unsigned sda, unsigned scl, uint8_t address, int reg, const uint8_t *write, uint8_t *read)
{
	uint32_t cfg[2], io[2];
	bool answered;

	if (!bus_setup()) {
		return ENODEV;
	}
	lck_mtx_lock(ktd_lock);
	bus_sda = sda;
	bus_scl = scl;
	cfg[0] = *(volatile uint32_t *)TLMM_CFG(sda);
	cfg[1] = *(volatile uint32_t *)TLMM_CFG(scl);
	io[0] = *(volatile uint32_t *)TLMM_IO(sda);
	io[1] = *(volatile uint32_t *)TLMM_IO(scl);
	ktd_line(sda, true);
	ktd_line(scl, true);
	ktd_half_bit();
	if (!ktd_level(sda) || !ktd_level(scl)) {
		answered = false;
		printf("i2c: gpio%u/%u (for %#x): the bus is not at rest (SDA %d, SCL %d): not touched\n", sda, scl, address,
		    ktd_level(sda), ktd_level(scl));
	} else {
		ktd_start();
		answered = ktd_byte_out((uint8_t)(address << 1));
		if (answered && reg >= 0) {
			answered = ktd_byte_out((uint8_t)reg);
			if (answered && write != NULL) {
				answered = ktd_byte_out(*write);
			} else if (answered) {
				ktd_start();
				answered = ktd_byte_out((uint8_t)(address << 1 | 1));
				if (answered) {
					*read = ktd_byte_in(false);
				}
			}
		}
		ktd_stop();
	}
	*(volatile uint32_t *)TLMM_IO(sda) = io[0] & 2;
	*(volatile uint32_t *)TLMM_IO(scl) = io[1] & 2;
	*(volatile uint32_t *)TLMM_CFG(sda) = cfg[0];
	*(volatile uint32_t *)TLMM_CFG(scl) = cfg[1];
	bus_sda = KTD_SDA;
	bus_scl = KTD_SCL;
	lck_mtx_unlock(ktd_lock);
	return answered ? 0 : EIO;
}

/* register `reg' of the KTD read (write NULL) or written; 0 or an error */
static int
ktd_transfer(uint8_t reg, const uint8_t *write, uint8_t *read)
{
	return bus_transfer(KTD_SDA, KTD_SCL, KTD_ADDRESS, reg, write, read);
}

/* the chip is there and is a KTD3136/7 (its id), looked at once */
static bool
ktd_ok(void)
{
	uint8_t id = 0;

	if (!ktd_checked) {
		int error = ktd_transfer(0x00, NULL, &id);

		ktd_checked = true;
		ktd_there = error == 0 && id == KTD_ID;
		printf("backlight: the KTD at 0x%x: %s, id %#x%s\n", KTD_ADDRESS, error ? "no answer" : "answers", id,
		    ktd_there ? "" : " -- not ours: no backlight control");
	}
	return ktd_there;
}

static int
ktd_read(uint8_t reg, uint8_t *value)
{
	return ktd_ok() ? ktd_transfer(reg, NULL, value) : ENODEV;
}

static int
ktd_write(uint8_t reg, uint8_t value)
{
	uint8_t back = 0;
	int error;

	if (!ktd_ok()) {
		return ENODEV;
	}
	if (reg < 0x02 || reg > 0x06) {
		return EPERM;
	}
	if ((error = ktd_transfer(reg, &value, NULL)) == 0 && (error = ktd_transfer(reg, NULL, &back)) == 0 && back != value) {
		printf("backlight: KTD %#x <- %#x, but it reads %#x\n", reg, value, back);
	}
	return error;
}

static int
backlight_get(void)
{
	uint8_t lo = 0, hi = 0;

	return ktd_read(0x04, &lo) == 0 && ktd_read(0x05, &hi) == 0 ? (int)((uint32_t)hi << 3 | (lo & 7)) : -1;
}

static int
backlight_set(int level)
{
	int error;

	level = level < 0 ? 0 : level > 2047 ? 2047 : level;
	if ((error = ktd_write(0x04, (uint8_t)(level & 7))) == 0) {
		error = ktd_write(0x05, (uint8_t)(level >> 3));         /* latches both */
	}
	return error;
}

static int
sysctl_ktd_peek SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	uint8_t v = 0;
	int value, error = ktd_read((uint8_t)ktd_reg, &v);

	if (error != 0) {
		return error;
	}
	value = v;
	return SYSCTL_OUT(req, &value, sizeof(value));
}

static int
sysctl_ktd_poke SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = -1, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (value < 0 || value > 0xff) {
		return EINVAL;
	}
	error = ktd_write((uint8_t)ktd_reg, (uint8_t)value);
	printf("backlight: KTD %#x <- %#x: %d\n", ktd_reg, value, error);
	return error;
}

SYSCTL_UINT(_kern_redwood, OID_AUTO, ktd_reg, CTLFLAG_RW | CTLFLAG_LOCKED, &ktd_reg, 0,
    "a register of the backlight chip, for ktd_peek and ktd_poke");
SYSCTL_PROC(_kern_redwood, OID_AUTO, ktd_peek, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_ktd_peek, "I", "the backlight chip's register ktd_reg");
SYSCTL_PROC(_kern_redwood, OID_AUTO, ktd_poke, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_ktd_poke, "I", "a byte written to the backlight chip's register ktd_reg (0x02 to 0x06)");

static int
sysctl_pmic_peek SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	uint8_t bytes[8];
	uint64_t value = 0;
	int error = pm_read(pmic_addr, bytes, 8);

	if (error != 0) {
		return error;
	}
	for (int i = 7; i >= 0; i--) {
		value = value << 8 | bytes[i];
	}
	return SYSCTL_OUT(req, &value, sizeof(value));
}

static int
sysctl_pmic_poke SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = -1, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (value < 0 || value > 0xff) {
		return EINVAL;
	}
	error = pm_write(pmic_addr, (uint8_t)value);
	printf("pmic: %#x <- %#x: %d\n", pmic_addr, value, error);
	return error;
}

static int
sysctl_backlight SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = backlight_get(), error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	return backlight_set(value);
}

SYSCTL_UINT(_kern_redwood, OID_AUTO, pmic_addr, CTLFLAG_RW | CTLFLAG_LOCKED, &pmic_addr, 0,
    "a PMIC register, 0xSSPPRR (slave, peripheral, register), for pmic_peek and pmic_poke");
SYSCTL_PROC(_kern_redwood, OID_AUTO, pmic_peek, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_pmic_peek, "Q", "the 8 PMIC registers from pmic_addr on, the first in the lowest byte");
SYSCTL_PROC(_kern_redwood, OID_AUTO, pmic_poke, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_pmic_poke, "I", "a byte written to pmic_addr (the backlight's PWM registers only)");
SYSCTL_PROC(_kern_redwood, OID_AUTO, backlight, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_backlight, "I", "the backlight's brightness, 0 (dark) to 2047");
SYSCTL_INT(_kern_redwood, OID_AUTO, backlight_follow, CTLFLAG_RW | CTLFLAG_LOCKED, &backlight_follow, 0,
    "1: iOS's display power requests switch the backlight");
SYSCTL_INT(_kern_redwood, OID_AUTO, backlight_off_arg, CTLFLAG_RW | CTLFLAG_LOCKED, &backlight_off_arg, 0,
    "the display power request's argument that means off");
SYSCTL_QUAD(_kern_redwood, OID_AUTO, display_power, CTLFLAG_RD | CTLFLAG_LOCKED, &display_power_arg,
    "the last display power request's first argument");
SYSCTL_QUAD(_kern_redwood, OID_AUTO, display_power_requests, CTLFLAG_RD | CTLFLAG_LOCKED, &display_power_requests,
    "display power requests seen");

/*
 * willow: the picture not read while nobody sees it (2026-12-16, a trial: off unless asked for).
 *
 * "Screen off" is the backlight alone: the panel and the display engine (MDSS, "DPU" 5.4) go on as UEFI left
 * them, and 60 times a second the whole picture, 10 MB, is read out of the memory -- 600 MB a second for a dark
 * screen. With kern.redwood.willow_scanout=1 the layer mixer is told, with the light off, to show its border
 * colour (black) and no layer, so that no pipe reads anything; with the light on it gets back exactly what it
 * had. Two registers of one control path: which layers the mixer has (CTL_LAYER) and "take it from the next
 * frame on" (CTL_FLUSH). Every register is read carefully first (willow_try_read32); if the path that feeds
 * the mixer is not found, nothing is written.
 *   2: only look: the control paths and the mixer said in the log.
 *   kern.redwood.willow_scanout_state   1: no layer now; 0: as UEFI left it; -1: not possible here
 */
#define WILLOW_MDP              0x05e00000UL
#define WILLOW_MDP_SIZE         0x84000UL
#define MDP_CTL(n)              (0x2000u + 0x200u * (n))
#define MDP_CTLS                6
#define CTL_LAYER_0             0x00            /* the mixer 0's layers; bit 24: its border colour behind them */
#define CTL_LAYER_EXT_0         0x40            /* ... more of them */
#define CTL_LAYER_EXT2_0        0x70
#define CTL_FLUSH               0x18
#define CTL_LAYER_BORDER        (1u << 24)
#define CTL_FLUSH_MIXER_0       (1u << 6)
#define CTL_FLUSH_CTL           (1u << 17)

extern bool willow_try_read32(const volatile uint32_t *at, uint32_t *value);       /* willow_wlan.c */
void willow_display_changed(void);                                                 /* redwood_osm.c */

static int scanout_wanted, scanout_state;
static vm_offset_t mdp;
static uint32_t scanout_ctl, scanout_kept[3];

static bool
mdp_read(uint32_t at, uint32_t *value)
{
	return willow_try_read32((const volatile uint32_t *)(mdp + at), value);
}

static void
willow_scanout(bool on)
{
	static const uint32_t layers[3] = { CTL_LAYER_0, CTL_LAYER_EXT_0, CTL_LAYER_EXT2_0 };
	uint32_t found = MDP_CTLS, kept[3] = { 0, 0, 0 }, value;

	if (on) {
		if (scanout_state == 1) {
			for (int i = 0; i < 3; i++) {
				*(volatile uint32_t *)(mdp + scanout_ctl + layers[i]) = scanout_kept[i];
			}
			__builtin_arm_dsb(0xf);
			*(volatile uint32_t *)(mdp + scanout_ctl + CTL_FLUSH) = CTL_FLUSH_MIXER_0 | CTL_FLUSH_CTL;
			__builtin_arm_dsb(0xf);
			scanout_state = 0;
		}
		return;
	}
	if (scanout_wanted == 0 || scanout_state != 0 || !bus_setup()) {        /* (bus_setup: only on willow) */
		return;
	}
	if (mdp == 0) {
		mdp = ml_io_map(WILLOW_MDP, WILLOW_MDP_SIZE);
	}
	for (uint32_t n = 0; n < MDP_CTLS; n++) {
		uint32_t flush = 0;

		if (!mdp_read(MDP_CTL(n) + CTL_LAYER_0, &value) || !mdp_read(MDP_CTL(n) + CTL_FLUSH, &flush)) {
			printf("display: the display engine's control path %u does not answer: the picture stays\n", n);
			scanout_state = -1;
			return;
		}
		if (scanout_wanted == 2) {
			printf("display: control path %u: layers of mixer 0 %#010x, flush %#x\n", n, value, flush);
		}
		if ((value & ~CTL_LAYER_BORDER) != 0 && found == MDP_CTLS) {
			found = n;
		}
	}
	if (scanout_wanted == 2) {
		return;
	}
	if (found == MDP_CTLS || !mdp_read(MDP_CTL(found) + CTL_LAYER_0, &kept[0]) ||
	    !mdp_read(MDP_CTL(found) + CTL_LAYER_EXT_0, &kept[1]) || !mdp_read(MDP_CTL(found) + CTL_LAYER_EXT2_0, &kept[2])) {
		printf("display: no control path feeds mixer 0: the picture stays\n");
		scanout_state = -1;
		return;
	}
	scanout_ctl = MDP_CTL(found);
	for (int i = 0; i < 3; i++) {
		scanout_kept[i] = kept[i];
		*(volatile uint32_t *)(mdp + scanout_ctl + layers[i]) = i == 0 ? CTL_LAYER_BORDER : 0;
	}
	__builtin_arm_dsb(0xf);
	*(volatile uint32_t *)(mdp + scanout_ctl + CTL_FLUSH) = CTL_FLUSH_MIXER_0 | CTL_FLUSH_CTL;
	__builtin_arm_dsb(0xf);
	scanout_state = 1;
	{
		static int said;

		if (said++ < 4) {
			printf("display: the light is off and the picture is not read (control path %u, its layers were %#x %#x %#x)\n",
			    found, kept[0], kept[1], kept[2]);
		}
	}
}

SYSCTL_INT(_kern_redwood, OID_AUTO, willow_scanout, CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, &scanout_wanted, 0,
    "1: with the screen off the display engine reads no picture; 2: only look at its registers");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_scanout_state, CTLFLAG_RD | CTLFLAG_LOCKED, &scanout_state, 0,
    "1: no picture is read now; 0: it is; -1: not possible here");

/* from the framebuffer (iokit/Kernel/MiniIOMobileFramebuffer.cpp), selector 12: RequestPowerChange */
void redwood_display_power(uint64_t arg0, uint64_t arg1, uint32_t count);

void
redwood_display_power(uint64_t arg0, uint64_t arg1, uint32_t count)
{
	static bool said_follow;

	if (!said_follow) {
		int level = -1;

		said_follow = true;
		PE_parse_boot_argn("backlight_follow", &backlight_follow, sizeof(backlight_follow));
		/*
		 * backlight_level=N: the brightness from backboardd's first request on. The firmware leaves
		 * the chip at its top (2047), which alone costs 250 to 330 mA (run 88: 312-426 mA out of the
		 * battery at 2047, 81 at 0, 136-194 at 1600-1800).
		 */
		if (PE_parse_boot_argn("backlight_level", &level, sizeof(level)) && level > 0 && level <= 2047) {
			printf("display: the backlight to %d (backlight_level): %d\n", level, backlight_set(level));
			backlight_kept = level;
		}
	}
	display_power_arg = arg0;
	if (display_power_requests++ < 200) {
		printf("display: power request %llu: %u argument(s) %#llx %#llx (backlight %d, follow %d)\n",
		    display_power_requests, count, arg0, arg1, backlight_get(), backlight_follow);
	}
	if (!backlight_follow || count == 0) {
		return;
	}
	if (arg0 == (uint64_t)(int64_t)backlight_off_arg) {
		int now = backlight_get();
		uint8_t mode = 0;

		if (now > 0) {
			backlight_kept = now;
		}
		backlight_set(0);
		display_dark = true;
		if (ktd_read(0x02, &mode) == 0 && mode != 0x98) {
			backlight_mode_kept = mode;
			ktd_write(0x02, 0x98);                          /* the chip's boost off */
		}
		willow_scanout(false);
		willow_display_changed();
	} else if ((display_dark = false), willow_scanout(true), willow_display_changed(), backlight_get() == 0) {
		if (backlight_mode_kept >= 0) {
			ktd_write(0x02, (uint8_t)backlight_mode_kept);
		}
		backlight_set(backlight_kept > 0 ? backlight_kept : 1000);
	}
}

/*
 * willow: the brightness iOS asks for (the AppleARMBacklight service in
 * iokit/Kernel/MiniIOMobileFramebuffer.cpp, which CoreBrightness drives). level >= 0 sets the KTD to
 * it, 0 to 2047 -- unless a display power request has switched the light off, when it is only kept
 * for the next "on". The level back (the kept one while dark), or -1 when the chip is not there.
 */
int willow_backlight_level(int level);

int
willow_backlight_level(int level)
{
	if (level < 0) {
		return display_dark ? backlight_kept : backlight_get();
	}
	level = level > 2047 ? 2047 : level;
	if (display_dark) {
		if (level > 0) {
			backlight_kept = level;
		}
		return backlight_kept;
	}
	if (backlight_set(level) != 0) {
		return -1;
	}
	if (level > 0) {
		backlight_kept = level;
	}
	return level;
}

/* ---- willow: which speaker amplifier, and the vibration motor ----------------------------------- */

extern void IOSleep(unsigned int milliseconds);
extern kern_return_t thread_terminate(thread_t thread);

/*
 * The speaker amplifier this phone has. willow's dt lists three, for the boards Xiaomi built: a
 * MAX98927 (0x3a) or a TAS2562 (0x4c) on QUP0 SE1 -- the KTD's own bus, GPIO 4/5 -- both reset by
 * GPIO 27, and a TAS2563 (0x4c) on QUP0 SE4 (GPIO 16/17), reset by GPIO 22. Each reset is let go for
 * the look (high, 5 ms) and put back as it was: the amplifier is only asked whether it is there.
 * kern.redwood.willow_amp: -1 not looked yet, else bits: 1 MAX98927, 2 TAS2562, 4 TAS2563.
 */
static int willow_amp = -1;

static void
pin_let_go(unsigned pin, uint32_t *cfg, uint32_t *io)
{
	*cfg = *(volatile uint32_t *)TLMM_CFG(pin);
	*io = *(volatile uint32_t *)TLMM_IO(pin);
	*(volatile uint32_t *)TLMM_IO(pin) = 2;
	*(volatile uint32_t *)TLMM_CFG(pin) = TLMM_OUTPUT;            /* plain GPIO, no pull, driving high */
}

static void
pin_put_back(unsigned pin, uint32_t cfg, uint32_t io)
{
	*(volatile uint32_t *)TLMM_IO(pin) = io & 2;
	*(volatile uint32_t *)TLMM_CFG(pin) = cfg;
}

static void
willow_amp_look(void)
{
	uint32_t cfg, io;
	int found = 0;

	if (!bus_setup()) {
		return;
	}
	pin_let_go(27, &cfg, &io);
	IOSleep(5);
	found |= bus_transfer(4, 5, 0x3a, -1, NULL, NULL) == 0 ? 1 : 0;
	found |= bus_transfer(4, 5, 0x4c, -1, NULL, NULL) == 0 ? 2 : 0;
	pin_put_back(27, cfg, io);
	pin_let_go(22, &cfg, &io);
	IOSleep(5);
	found |= bus_transfer(16, 17, 0x4c, -1, NULL, NULL) == 0 ? 4 : 0;
	pin_put_back(22, cfg, io);
	willow_amp = found;
	printf("willow: speaker amplifier: %s (QUP0 SE1: 0x3a %s, 0x4c %s; QUP0 SE4: 0x4c %s)\n",
	    found == 1 ? "MAX98927" : found == 2 ? "TAS2562" : found == 4 ? "TAS2563" : found == 0 ? "NONE ANSWERS" : "SEVERAL ANSWER",
	    found & 1 ? "answers" : "-", found & 2 ? "answers" : "-", found & 4 ? "answers" : "-");
}

/*
 * The vibration motor: an ERM on the PMI632's vibrator LDO (willow-driver-research.md, 5): 3.0 V,
 * switched by EN_CTL bit 7. iOS plays its haptics as sound on the "Actuator" output of our HAL
 * plug-in (userland/src/audio_plugin.c), which writes it to /dev/redwood-haptic -- redwood's node
 * (bsd/dev/redwood_haptic.c, haptic=5, an AW86927 there), made here on willow. An ERM can only be
 * on or off: on while iOS's waveform is heard (and VIB_MIN_MS at least, a tap must be felt), never
 * longer than VIB_MAX_MS at once, then as long a rest. kern.redwood.willow_vibrate=N: N ms of
 * vibration, for a test; read, the number played.
 */
#define VIB_MV                  3000
#define VIB_MIN_MS              40
#define VIB_MAX_MS              1000
#define VIB_HEARD_US            30000           /* a write of iOS's this recent: it is still playing */
#define VIB_SILENT_BELOW        1000            /* of 32767 */

static lck_grp_t *vib_group;
static lck_mtx_t *vib_lock;
static uint64_t vib_heard_us, vib_test_until_us;
static uint64_t vib_frames, vib_plays, vib_capped;
static bool vib_ready;

static uint64_t
vib_now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_USEC;
}

/* From the audio server's I/O thread: does not wait for the motor. */
static int
vib_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t samples[256];
	int error = 0;

	while (uio_resid(uio) >= 2) {
		user_ssize_t bytes = uio_resid(uio);
		uint32_t peak = 0;

		if (bytes > (user_ssize_t)sizeof(samples)) {
			bytes = sizeof(samples);
		}
		bytes &= ~(user_ssize_t)1;
		if ((error = uiomove((caddr_t)samples, (int)bytes, uio)) != 0) {
			break;
		}
		for (unsigned i = 0; i < bytes / 2; i++) {
			uint32_t v = samples[i] < 0 ? (uint32_t)-(int32_t)samples[i] : (uint32_t)samples[i];

			peak = v > peak ? v : peak;
		}
		vib_frames += (uint64_t)bytes / 2;
		if (peak > VIB_SILENT_BELOW && vib_ready) {
			lck_mtx_lock(vib_lock);
			vib_heard_us = vib_now_us();
			wakeup(&vib_heard_us);
			lck_mtx_unlock(vib_lock);
		}
	}
	return error;
}

static int
vib_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static const struct cdevsw vib_cdevsw = {
	.d_open = vib_open, .d_close = vib_open, .d_read = eno_rdwrt, .d_write = vib_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static bool
vib_switch(bool on)
{
	int error = pm_write(VIB_PPID << 8 | VIB_EN_CTL, on ? 0x80 : 0x00);

	if (error != 0) {
		printf("willow: vibrator: switching %s failed (%d): given up\n", on ? "on" : "off", error);
		vib_ready = false;
	}
	return error == 0;
}

static bool
vib_wanted(uint64_t now)
{
	return (vib_heard_us != 0 && now - vib_heard_us < VIB_HEARD_US) || now < vib_test_until_us;
}

static void
vib_serve(void)
{
	uint64_t since = 0, rest_until = 0;
	bool on = false;

	for (;;) {
		uint64_t now = vib_now_us();
		bool want = vib_wanted(now);

		if (!vib_ready) {
			return;
		}
		if (!on && want && now >= rest_until) {
			if (!vib_switch(true)) {
				return;
			}
			on = true;
			since = now;
			if (++vib_plays <= 5) {
				printf("willow: vibrator: on (%llu)\n", vib_plays);
			}
		} else if (on && ((!want && now - since >= VIB_MIN_MS * 1000ULL) || now - since >= VIB_MAX_MS * 1000ULL)) {
			if (now - since >= VIB_MAX_MS * 1000ULL) {
				vib_capped++;
				rest_until = now + VIB_MAX_MS * 1000ULL;
				vib_test_until_us = 0;
			}
			if (!vib_switch(false)) {
				return;
			}
			on = false;
		}
		if (!on && !want) {
			/* nothing to play: asleep until iOS writes something to be felt (no polling while idle) */
			lck_mtx_lock(vib_lock);
			if (!vib_wanted(vib_now_us())) {
				(void)msleep(&vib_heard_us, vib_lock, PRIBIO, "willow-vib", NULL);
			}
			lck_mtx_unlock(vib_lock);
		} else {
			IOSleep(4);
		}
	}
}

static bool
vib_setup(void)
{
	uint8_t id[2] = { 0, 0 }, status = 0, vset[2] = { 0, 0 };
	int major;

	if (pm_read(VIB_PPID << 8 | 0x04, id, 2) != 0 || pm_read(VIB_PPID << 8 | VIB_STATUS1, &status, 1) != 0) {
		printf("willow: vibrator: the PMI632's 0x5700 cannot be read: no vibration\n");
		return false;
	}
	if (pm_write(VIB_PPID << 8 | VIB_EN_CTL, 0x00) != 0 || pm_write(VIB_PPID << 8 | VIB_VSET_LB, VIB_MV & 0xff) != 0 ||
	    pm_write(VIB_PPID << 8 | VIB_VSET_UB, VIB_MV >> 8) != 0 || pm_read(VIB_PPID << 8 | VIB_VSET_LB, vset, 2) != 0) {
		printf("willow: vibrator: type %#x subtype %#x, but it cannot be written to: no vibration\n", id[0], id[1]);
		return false;
	}
	vib_group = lck_grp_alloc_init("willow-vib", LCK_GRP_ATTR_NULL);
	vib_lock = lck_mtx_alloc_init(vib_group, LCK_ATTR_NULL);
	major = cdevsw_add(-1, &vib_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "redwood-haptic") == NULL) {
		printf("willow: vibrator: /dev/redwood-haptic cannot be made\n");
		return false;
	}
	vib_ready = true;
	printf("willow: vibrator: PMI632 0x5700 (type %#x subtype %#x, status %#x), %u mV: iOS's haptics on "
	    "/dev/redwood-haptic switch it\n", id[0], id[1], status, (uint32_t)(vset[1] << 8 | vset[0]));
	return true;
}

static int
sysctl_willow_vibrate SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = (int)vib_plays, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (!vib_ready) {
		return ENODEV;
	}
	if (value < 0 || value > VIB_MAX_MS) {
		return EINVAL;
	}
	lck_mtx_lock(vib_lock);
	vib_test_until_us = vib_now_us() + (uint64_t)value * 1000;
	wakeup(&vib_heard_us);
	lck_mtx_unlock(vib_lock);
	return 0;
}

SYSCTL_INT(_kern_redwood, OID_AUTO, willow_amp, CTLFLAG_RD | CTLFLAG_LOCKED, &willow_amp, 0,
    "the speaker amplifier that answers: 1 MAX98927, 2 TAS2562, 4 TAS2563 (-1 not looked)");
SYSCTL_PROC(_kern_redwood, OID_AUTO, willow_vibrate, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    sysctl_willow_vibrate, "I", "write N: N ms of vibration (a test); read: vibrations played");
SYSCTL_QUAD(_kern_redwood, OID_AUTO, willow_haptic_frames, CTLFLAG_RD | CTLFLAG_LOCKED, &vib_frames,
    "samples iOS has written to /dev/redwood-haptic");

static void
willow_extras_thread(__unused void *parameter, __unused wait_result_t result)
{
	IOSleep(3000);                          /* (devfs and the RPM's work of the boot done) */
	willow_amp_look();
	if (vib_setup()) {
		vib_serve();
	}
	thread_terminate(current_thread());
}

/* From redwood_battery_init, on every phone: on willow (device=willow), the thread above. */
static void
willow_extras_start(void)
{
	char device[16] = "";
	thread_t thread;

	if (!PE_parse_boot_arg_str("device", device, sizeof(device)) || strcmp(device, "willow") != 0) {
		return;
	}
	if (kernel_thread_start(willow_extras_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/* ---- willow: for the cores' speed (redwood_osm.c, cpu_thread): the screen switched off, a charger in ---- */

int willow_display_is_dark(void);
int willow_on_charger(void);

int
willow_display_is_dark(void)
{
	return display_dark ? 1 : 0;
}

int
willow_on_charger(void)
{
	return battery_charger_present;
}

/*
 * willow: WillowCam, step 1, its first look (docs/willowcam.md): how the cameras' power domain and
 * clocks are before anything is touched -- read only, in GCC, which is always on (nothing of the
 * camera block itself is read: with its clocks off that could stop the bus).
 * sysctl kern.redwood.willow_cam_look=1: the lines in the kernel's log; read: how often it looked.
 */
#define WILLOW_GCC              0x1400000UL
#define WILLOW_GCC_SIZE         0x60000UL

static int willow_cam_looks;

static void
willow_cam_look(void)
{
	static const struct { const char *name; uint32_t offset; char kind; } regs[] = {
		/* kind: g a GDSC (bit 31 on), b a branch (bit 31 off, bit 0 enabled), r an RCG's command (bit 31 off), c its config */
		{ "camss_top GDSC", 0x5607c, 'g' },
		{ "camss_top_ahb", 0x560a0, 'b' },
		{ "cci_ahb", 0x52020, 'b' },
		{ "camss_cci", 0x5201c, 'b' },
		{ "cci RCG", 0x52004, 'r' },
		{ "cci RCG config", 0x52008, 'c' },
		{ "mclk0", 0x51018, 'b' },
		{ "mclk1", 0x51034, 'b' },
		{ "mclk2", 0x51050, 'b' },
		{ "mclk3", 0x5106c, 'b' },
		{ "mclk0 RCG", 0x51000, 'r' },
		{ "mclk0 RCG config", 0x51004, 'c' },
		{ "mclk1 RCG", 0x5101c, 'r' },
		{ "mclk1 RCG config", 0x51020, 'c' },
		{ "csiphy0", 0x55018, 'b' },
		{ "csid0", 0x5504c, 'b' },
	};
	static vm_offset_t gcc;

	if (gcc == 0) {
		gcc = ml_io_map(WILLOW_GCC, WILLOW_GCC_SIZE);
	}
	willow_cam_looks++;
	printf("willow: cam: look %d, GCC (0x1400000), nothing written:\n", willow_cam_looks);
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		uint32_t v = *(volatile uint32_t *)(gcc + regs[i].offset);

		switch (regs[i].kind) {
		case 'g':
			printf("willow: cam:   %-16s +%#x = %#010x: %s\n", regs[i].name, regs[i].offset, v,
			    (v & 0x80000000U) ? "powered" : "OFF");
			break;
		case 'b':
			printf("willow: cam:   %-16s +%#x = %#010x: %s%s\n", regs[i].name, regs[i].offset, v,
			    (v & 0x80000000U) ? "OFF" : "running", (v & 1) ? ", enabled" : "");
			break;
		case 'r':
			printf("willow: cam:   %-16s +%#x = %#010x: root %s\n", regs[i].name, regs[i].offset, v,
			    (v & 0x80000000U) ? "OFF" : "on");
			break;
		default:
			printf("willow: cam:   %-16s +%#x = %#010x: source %u, divider field %u, mode %u\n", regs[i].name,
			    regs[i].offset, v, (v >> 8) & 7, v & 0x1f, (v >> 12) & 3);
			break;
		}
	}
}

static int
sysctl_willow_cam_look SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = willow_cam_looks, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (!bus_setup()) {                     /* (willow only) */
		return ENODEV;
	}
	if (value == 1) {
		willow_cam_look();
	}
	return 0;
}

SYSCTL_PROC(_kern_redwood, OID_AUTO, willow_cam_look, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_willow_cam_look, "I", "write 1: the cameras' power domain and clocks in the log (read only); read: looks so far");
