/*
 * willow: WillowCam, step 1 -- which image sensors this Redmi Note 8T has (docs/willowcam.md).
 *
 * Xiaomi built the phone with several sensors for each of its cameras, and which one is in a given
 * phone only the sensors themselves say. To ask them, the camera block of the SoC (CCI, CSIPHY, CSID,
 * VFE) is not needed at all: a sensor wants its supplies, a clock on its MCLK pin, its reset let go,
 * and then answers on an I2C bus, which is done here by hand on the CCI's pins (as the backlight
 * and the amplifier in redwood_battery.c). So nothing but GCC, the pins and one LDO is touched.
 *
 *   sysctl -w kern.redwood.willow_cam_probe=1   each socket in turn: power, clock, reset, scan, power off
 *   sysctl -w kern.redwood.willow_cam_probe=2   only read: the pins and the clocks as they are
 *   sysctl -w kern.redwood.willow_cam_probe=10  socket 0 alone (11: socket 1, ... 14: socket 4)
 *   sysctl kern.redwood.willow_cam_probe        how many addresses answered last time (-1: not asked yet)
 *
 * Sources: the phone's own device tree (qcom,cci@5c0c000 and the qcom,camera@N below it); the
 * register offsets of GCC as Linux describes them for the SM6125, and the pins' tiles out of the table
 * in a Linux kernel that runs on this phone.
 *
 * NOT SAFE YET: both times it was used (2026-12-16, runs 1025 and 1026, with the modem running) the
 * phone went down at once, the second time with nothing but reads (=2). Why is not known.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <libkern/OSAtomic.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/sysctl.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void IOSleep(unsigned int milliseconds);
extern bool redwood_rpm_ldo(const char *what, uint32_t id, uint32_t microvolts);    /* redwood_rpm.c */

SYSCTL_DECL(_kern_redwood);

/* ---- the pins ---- */

enum { WEST, SOUTH, EAST, TILES };

static const uint32_t tile_phys[TILES] = { 0x00500000, 0x00900000, 0x00d00000 };
static vm_offset_t tile[TILES];
static vm_offset_t gcc;

#define TILE_SIZE               0x90000         /* the pins up to 143 */
#define PIN_PULL_UP             3u              /* [1:0] pull, [5:2] function, [8:6] drive (0: 2 mA), [9] output */
#define PIN_FUNCTION(f)         ((uint32_t)(f) << 2)
#define PIN_OUTPUT              (1u << 9)

static const struct { uint8_t pin, tile; } pins[] = {
	{ 34, SOUTH }, { 35, SOUTH }, { 36, SOUTH }, { 37, SOUTH }, { 38, EAST }, { 39, EAST }, { 40, EAST },
	{ 41, EAST }, { 42, EAST }, { 44, SOUTH }, { 45, SOUTH }, { 46, SOUTH }, { 47, SOUTH }, { 48, SOUTH },
	{ 49, SOUTH }, { 86, SOUTH }, { 119, SOUTH }, { 131, SOUTH },
	{ 100, SOUTH }, { 101, SOUTH }, { 123, EAST },  /* the "custom" ones: only looked at */
};
#define PINS                    (sizeof(pins) / sizeof(pins[0]))

static volatile uint32_t *
pin_cfg(unsigned pin)
{
	for (unsigned i = 0; i < PINS; i++) {
		if (pins[i].pin == pin) {
			return (volatile uint32_t *)(tile[pins[i].tile] + 0x1000UL * pin);
		}
	}
	panic("willow: cam: pin %u is not in the table", pin);
}

static volatile uint32_t *
pin_io(unsigned pin)                            /* bit 0 in, bit 1 out */
{
	return pin_cfg(pin) + 1;
}

static void
pin_drive(unsigned pin, bool high)
{
	*pin_io(pin) = high ? 2 : 0;
	*pin_cfg(pin) = PIN_OUTPUT;
}

/* ---- I2C by hand, 100 kHz at most ---- */

static unsigned sda, scl;

static void
half_bit(void)
{
	uint64_t until;

	nanoseconds_to_absolutetime(5 * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
	}
}

static void
line(unsigned pin, bool high)
{
	*pin_io(pin) = 0;
	*pin_cfg(pin) = PIN_PULL_UP | (high ? 0 : PIN_OUTPUT);
}

static bool
level(unsigned pin)
{
	return *pin_io(pin) & 1;
}

static void
i2c_start(void)
{
	line(sda, true);
	half_bit();
	line(scl, true);
	half_bit();
	line(sda, false);
	half_bit();
	line(scl, false);
	half_bit();
}

static void
i2c_stop(void)
{
	line(sda, false);
	half_bit();
	line(scl, true);
	half_bit();
	line(sda, true);
	half_bit();
}

static bool
i2c_bit(bool out)
{
	bool in;

	line(sda, out);
	half_bit();
	line(scl, true);
	for (unsigned stretched = 0; !level(scl) && stretched < 100; stretched++) {
		half_bit();
	}
	half_bit();
	in = level(sda);
	line(scl, false);
	return in;
}

static bool
i2c_out(uint8_t byte)
{
	for (int bit = 7; bit >= 0; bit--) {
		i2c_bit((byte >> bit) & 1);
	}
	return !i2c_bit(true);
}

static uint8_t
i2c_in(bool more)
{
	uint8_t byte = 0;

	for (int bit = 7; bit >= 0; bit--) {
		byte = (uint8_t)(byte << 1 | i2c_bit(true));
	}
	i2c_bit(!more);
	return byte;
}

static bool
i2c_at_rest(void)
{
	line(sda, true);
	line(scl, true);
	half_bit();
	return level(sda) && level(scl);
}

/* is there somebody at the address: it alone is sent, no data */
static bool
i2c_there(uint8_t address)
{
	bool there;

	i2c_start();
	there = i2c_out((uint8_t)(address << 1));
	i2c_stop();
	return there;
}

/* `count' bytes from register `reg', whose number has `wide' bytes (1 or 2) */
static bool
i2c_read(uint8_t address, uint16_t reg, unsigned wide, uint8_t *bytes, unsigned count)
{
	bool good;

	i2c_start();
	good = i2c_out((uint8_t)(address << 1));
	if (good && wide == 2) {
		good = i2c_out((uint8_t)(reg >> 8));
	}
	if (good) {
		good = i2c_out((uint8_t)reg);
	}
	if (good) {
		i2c_start();
		good = i2c_out((uint8_t)(address << 1 | 1));
	}
	for (unsigned i = 0; good && i < count; i++) {
		bytes[i] = i2c_in(i + 1 < count);
	}
	i2c_stop();
	return good;
}

/* ---- the sensors' clocks, MCLK0 to 3, from the crystal: 19.2 MHz ---- */

#define GCC_PHYS                0x01400000
#define GCC_SIZE                0x60000
#define CAMSS_TOP_GDSC          0x5607c         /* bit 0: collapse it; bit 31: it is powered */

static const uint32_t mclk_rcg[4] = { 0x51000, 0x5101c, 0x51038, 0x51054 };    /* +4 its config, +0x18 its branch */
static bool gdsc_ours;

static uint32_t
gcc_rd(uint32_t at)
{
	return *(volatile uint32_t *)(gcc + at);
}

static void
gcc_wr(uint32_t at, uint32_t value)
{
	*(volatile uint32_t *)(gcc + at) = value;
	__builtin_arm_dsb(15);
}

/* until the register's bits under `mask' are `value', 1 ms at most */
static bool
gcc_wait(uint32_t at, uint32_t mask, uint32_t value)
{
	for (unsigned tries = 0; tries < 200; tries++) {
		if ((gcc_rd(at) & mask) == value) {
			return true;
		}
		half_bit();
	}
	return false;
}

static bool
mclk_on(unsigned n)
{
	uint32_t rcg = mclk_rcg[n];
	bool good;

	gcc_wr(rcg + 4, 0);                             /* source 0, the crystal; not divided; no M/N */
	gcc_wr(rcg, gcc_rd(rcg) | 1);                   /* take the config */
	good = gcc_wait(rcg, 1, 0);
	gcc_wr(rcg + 0x18, gcc_rd(rcg + 0x18) | 1);
	good = gcc_wait(rcg + 0x18, 1u << 31, 0) && good;
	if (!good && !gdsc_ours && (gcc_rd(CAMSS_TOP_GDSC) & (1u << 31)) == 0) {
		gcc_wr(CAMSS_TOP_GDSC, gcc_rd(CAMSS_TOP_GDSC) & ~1u);
		gdsc_ours = true;
		printf("willow: cam: MCLK%u does not run by itself: the cameras' power domain switched on: %s\n", n,
		    gcc_wait(CAMSS_TOP_GDSC, 1u << 31, 1u << 31) ? "powered" : "STILL OFF");
		gcc_wr(rcg, gcc_rd(rcg) | 1);
		good = gcc_wait(rcg, 1, 0) && gcc_wait(rcg + 0x18, 1u << 31, 0);
	}
	if (!good) {
		printf("willow: cam: MCLK%u: DOES NOT RUN (command %#x, config %#x, branch %#x)\n", n, gcc_rd(rcg),
		    gcc_rd(rcg + 4), gcc_rd(rcg + 0x18));
	}
	return good;
}

static void
mclk_off(unsigned n)
{
	gcc_wr(mclk_rcg[n] + 0x18, gcc_rd(mclk_rcg[n] + 0x18) & ~1u);
}

/* ---- the sockets, as the device tree has them ---- */

/*
 * The supplies: PM6125's L12 is everybody's 1.8 V (I/O); GPIO 131 is a 2.8 V regulator (analogue);
 * the others switch a socket's own regulators. (The tree also names a PM8008 for some of them, but
 * that node is disabled on willow. Sockets 1 and 2 have "custom" pins 100 and 101, socket 3 has 123,
 * "cam_sel": what they select is not known to us yet, so they are only read.)
 */
static const struct camera_socket {
	uint8_t sda, scl, mclk, mclk_pin, mclk_function, reset, enables[4];
} sockets[] = {
	{ 37, 38, 0, 34, 1, 48, { 131, 41, 119, 86 } },
	{ 37, 38, 2, 36, 1, 46, { 131 } },
	{ 39, 40, 2, 36, 1, 42, { 131, 49 } },
	{ 39, 40, 1, 35, 1, 45, { 131, 49 } },
	{ 39, 40, 3, 44, 7, 47, { 131, 86 } },
};
#define SOCKETS                 (sizeof(sockets) / sizeof(sockets[0]))

static int cam_answers = -1;
static volatile UInt32 cam_busy;

/* what is at the address: numbers that identify the sensors Xiaomi used (docs/willowcam.md), raw */
static void
cam_who(unsigned socket, uint8_t address)
{
	static const struct { uint16_t reg; uint8_t wide, count; } ids[] = {
		{ 0xf0, 1, 2 }, { 0x02, 1, 2 }, { 0x0000, 2, 2 }, { 0x0016, 2, 2 }, { 0x300a, 2, 3 },
	};
	char text[160] = "";
	uint8_t bytes[8];
	size_t at = 0;

	if (address == 0x0c) {                          /* a lens driver: two bytes sent would move the lens */
		printf("willow: cam: socket %u: %#04x: a lens driver (autofocus), by its address\n", socket, address);
		return;
	}
	if (address >= 0x50 && address <= 0x57) {
		if (i2c_read(address, 0, 2, bytes, 8)) {
			printf("willow: cam: socket %u: %#04x: a memory (the module's calibration), by its address: "
			    "%02x %02x %02x %02x %02x %02x %02x %02x\n", socket, address, bytes[0], bytes[1], bytes[2], bytes[3],
			    bytes[4], bytes[5], bytes[6], bytes[7]);
		}
		return;
	}
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		bool good = i2c_read(address, ids[i].reg, ids[i].wide, bytes, ids[i].count);

		at += (size_t)scnprintf(text + at, sizeof(text) - at, " [%0*x]", 2 * ids[i].wide, ids[i].reg);
		if (!good) {
			at += (size_t)scnprintf(text + at, sizeof(text) - at, "-");
		}
		for (unsigned b = 0; good && b < ids[i].count; b++) {
			at += (size_t)scnprintf(text + at, sizeof(text) - at, "%02x", bytes[b]);
		}
	}
	printf("willow: cam: socket %u: %#04x (%#04x with the direction bit) ANSWERS:%s\n", socket, address, address << 1, text);
}

static int
cam_socket(unsigned n)
{
	const struct camera_socket *s = &sockets[n];
	uint8_t found[16];
	unsigned count = 0;
	bool clock;

	for (unsigned i = 0; i < sizeof(s->enables) && s->enables[i] != 0; i++) {
		pin_drive(s->enables[i], true);
		IOSleep(1);
	}
	clock = mclk_on(s->mclk);
	*pin_cfg(s->mclk_pin) = PIN_FUNCTION(s->mclk_function);
	IOSleep(5);
	pin_drive(s->reset, true);
	IOSleep(20);

	sda = s->sda;
	scl = s->scl;
	if (!i2c_at_rest()) {
		printf("willow: cam: socket %u: the bus (GPIO %u/%u) is not at rest: SDA %d, SCL %d\n", n, sda, scl, level(sda), level(scl));
	} else {
		for (uint8_t address = 0x08; address <= 0x77 && count < sizeof(found); address++) {
			if (i2c_there(address)) {
				found[count++] = address;
			}
		}
		printf("willow: cam: socket %u: MCLK%u %s, reset GPIO %u let go, bus GPIO %u/%u: %u address%s answer%s%s\n", n, s->mclk,
		    clock ? "runs" : "OFF", s->reset, sda, scl, count, count == 1 ? "" : "es", count == 1 ? "s" : "",
		    count == sizeof(found) ? " (and maybe more: something holds SDA low?)" : "");
		for (unsigned i = 0; i < count && count < sizeof(found); i++) {
			cam_who(n, found[i]);
		}
	}

	pin_drive(s->reset, false);
	IOSleep(1);
	*pin_cfg(s->mclk_pin) = 0;
	mclk_off(s->mclk);
	for (unsigned i = sizeof(s->enables); i-- > 0;) {
		if (s->enables[i] != 0) {
			pin_drive(s->enables[i], false);
		}
	}
	IOSleep(20);                                    /* the supplies empty before the next one */
	return count == sizeof(found) ? 0 : (int)count;
}

static void
cam_probe(unsigned first, unsigned last)
{
	uint32_t kept[PINS][2];
	int answers = 0;

	printf("willow: cam: probe: L12 (1.8 V I/O) on, then sockets %u to %u: power, 19.2 MHz, reset, who answers\n", first, last);
	for (unsigned i = 0; i < PINS; i++) {
		kept[i][0] = *pin_cfg(pins[i].pin);
		kept[i][1] = *pin_io(pins[i].pin);
	}
	for (unsigned n = 0; n < SOCKETS; n++) {        /* everybody in reset: only the socket asked may answer */
		pin_drive(sockets[n].reset, false);
	}
	if (!redwood_rpm_ldo("the cameras' 1.8 V I/O (pm6125_l12)", 12, 1800000)) {
		printf("willow: cam: the RPM did not take the request for L12: going on, it may be on already\n");
	}
	IOSleep(5);
	for (unsigned n = first; n <= last; n++) {
		answers += cam_socket(n);
	}
	for (unsigned i = 0; i < PINS; i++) {
		*pin_io(pins[i].pin) = kept[i][1] & 2;
		*pin_cfg(pins[i].pin) = kept[i][0];
	}
	if (gdsc_ours) {
		gcc_wr(CAMSS_TOP_GDSC, gcc_rd(CAMSS_TOP_GDSC) | 1);
		gdsc_ours = false;
	}
	cam_answers = answers;
	printf("willow: cam: probe: done, %d addresses answered; the pins are as they were, L12 stays on\n", answers);
}

/* nothing is changed: what the pins and the sensors' clocks are now */
static void
cam_look(void)
{
	static const char *const tiles[TILES] = { "west", "south", "east" };

	for (unsigned i = 0; i < PINS; i++) {
		uint32_t cfg = *pin_cfg(pins[i].pin), io = *pin_io(pins[i].pin);

		printf("willow: cam: GPIO %u (%s): %#x: function %u, pull %u, %s; reads %u\n", pins[i].pin, tiles[pins[i].tile], cfg,
		    (cfg >> 2) & 0xf, cfg & 3, (cfg & PIN_OUTPUT) ? "output" : "input", io & 1);
	}
	for (unsigned n = 0; n < sizeof(mclk_rcg) / sizeof(mclk_rcg[0]); n++) {
		printf("willow: cam: MCLK%u: command %#x, config %#x, branch %#x\n", n, gcc_rd(mclk_rcg[n]), gcc_rd(mclk_rcg[n] + 4),
		    gcc_rd(mclk_rcg[n] + 0x18));
	}
}

static bool
cam_setup(void)
{
	char device[16] = "";

	if (gcc != 0) {
		return true;
	}
	if (!PE_parse_boot_arg_str("device", device, sizeof(device)) || strcmp(device, "willow") != 0) {
		return false;
	}
	for (unsigned t = 0; t < TILES; t++) {
		tile[t] = ml_io_map(tile_phys[t], TILE_SIZE);
	}
	gcc = ml_io_map(GCC_PHYS, GCC_SIZE);
	return true;
}

static int
sysctl_willow_cam_probe SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = cam_answers, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (value != 1 && value != 2 && (value < 10 || value >= 10 + (int)SOCKETS)) {
		return EINVAL;
	}
	if (!OSCompareAndSwap(0, 1, &cam_busy)) {
		return EBUSY;
	}
	if (!cam_setup()) {
		error = ENODEV;
	} else if (value == 2) {
		cam_look();
	} else if (value == 1) {
		cam_probe(0, SOCKETS - 1);
	} else {
		cam_probe((unsigned)value - 10, (unsigned)value - 10);
	}
	OSCompareAndSwap(1, 0, &cam_busy);
	return error;
}

SYSCTL_PROC(_kern_redwood, OID_AUTO, willow_cam_probe, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_willow_cam_probe, "I", "write 1: which image sensors answer (the log says); 10-14: one socket; 2: only look; read: answers");
