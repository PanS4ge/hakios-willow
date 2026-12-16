/*
 * The radio's bus on the Redmi Note 8T, and where the driver is entered: what lx_bus.c is for ath11k
 * on redwood, for ath10k and the WCN3990.
 *
 * ath10k's own bus file (snoc.c: the copy engines, which service goes over which, the buffers) is used as
 * it is, compiled into this one below. The platform it is written for is made of the headers in
 * include10k (supplies, clocks, an IOMMU: nothing to do here) and of what stands before it here: one device,
 * its registers (0xc800000), and interrupts that are not -- a thread looks at the copy engines every
 * millisecond and calls the driver's NAPI poll, which is what it would do on an interrupt.
 *
 * The driver's QMI file is not built. Its conversation with the firmware -- memory, board file,
 * calibration, up to "ready" -- the kernel has had before lx_start() is called (bsd/dev/willow_wlan.c);
 * the one thing left of it, the copy engines' set-up and the firmware's mode, goes through
 * lx_os_radio_mode().
 *
 * What the kernel is told (boot-args): wifi_scan=1, wifi_join=1, wifi_station=1, wifi_quiet=1 as in
 * lx_bus.c; wifi_debug=MASK the driver's own debug mask (ATH10K_DBG_...).
 */
#include <linux/kernel.h>
#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/skbuff.h>

#include <lx_os.h>
#include "lx.h"

/* ---- the platform device ------------------------------------------------------------------------------- */

#define RADIO_REGISTERS		0x0c800000ull	/* dt: qcom,icnss@C800000, "membase" */
#define RADIO_REGISTERS_SIZE	0x00800000u
#define FIRMWARE_MEMORY		0x53300000ull	/* dt: wlan_msa_region@53300000 */
#define FIRMWARE_MEMORY_SIZE	0x00100000u
#define RADIO_INTERRUPTS	12
#define FIRST_INTERRUPT		1		/* (a number of ours: the driver wants one for each copy engine) */

static struct {
	u8 *registers;
	volatile bool mission;		/* the firmware has been asked for mission mode, and for no other since */
	unsigned long long reads, writes, refused, asleep;

	/* the interrupts' handler, and the NAPI poll it would schedule */
	struct napi_struct *napi;
	struct mutex service;		/* held while the rings are looked at */
	volatile bool polls;		/* napi_enable() */
	volatile bool interrupts;	/* enable_irq() */
	volatile bool looking, looks;	/* the thread is wanted; runs */
	unsigned long long rounds, busy, lines;	/* looks at the rings, those that found something, those a line called for */
} bus;

struct resource *
platform_get_resource_byname(struct platform_device *pdev, unsigned type, const char *name)
{
	static struct resource registers = { .start = RADIO_REGISTERS, .end = RADIO_REGISTERS + RADIO_REGISTERS_SIZE - 1 };

	return (&registers);
}

int
platform_get_irq(struct platform_device *pdev, unsigned index)
{
	return (FIRST_INTERRUPT + (int)index);
}

int
of_reserved_mem_region_to_resource(const struct device_node *np, unsigned int index, struct resource *res)
{
	res->start = FIRMWARE_MEMORY;
	res->end = FIRMWARE_MEMORY + FIRMWARE_MEMORY_SIZE - 1;
	return (0);
}

/* (the firmware's memory is the firmware's: the driver wants to see it only to keep what a crash leaves there) */
static inline void *
lx_no_memremap(void)
{
	return ((void *)8);
}
#define devm_memremap(dev, at, size, how)	lx_no_memremap()
#ifndef MEMREMAP_WT
#define MEMREMAP_WT	0
#endif

int
of_property_read_string(const struct device_node *np, const char *name, const char **out)
{
	return (-EINVAL);
}

int
of_property_read_string_index(const struct device_node *np, const char *name, int index, const char **out)
{
	return (-EINVAL);
}

int
of_property_read_u32_index(const struct device_node *np, const char *name, u32 index, u32 *out)
{
	return (-EINVAL);
}

const struct property *
of_find_property(const struct device_node *np, const char *name, int *length)
{
	return (NULL);
}

const void *
of_get_property(const struct device_node *np, const char *name, int *length)
{
	return (NULL);
}

struct device_node *
of_get_child_by_name(const struct device_node *np, const char *name)
{
	return (NULL);
}

bool
of_machine_is_compatible(const char *compatible)
{
	return (false);
}

/* The radio's own address, which the driver asks its device for before it takes the firmware's. */
int
linuxkpi_device_get_mac_address(struct device *dev, char *address)
{
	return (lx_os_radio_address((unsigned char *)address) ? 0 : -ENOENT);
}

/* ---- registers -------------------------------------------------------------------------------------------- */

/*
 * They answer while the firmware is in mission mode; outside it an access may end the kernel (it
 * did on redwood's radio), so nothing is let through then.
 */
static bool
refused(const volatile void *at)
{
	if (bus.mission) {
		return (false);
	}
	if (bus.refused++ < 8) {
		lx_tell("lx: the radio's +%#lx is reached for while the firmware is not in mission mode: NOT DONE\n",
		    (unsigned long)((const volatile u8 *)at - bus.registers));
	}
	return (true);
}

/* The radio did not answer: it is asleep, most likely. The kernel lives through that (willow_wlan.c); said a few times. */
static void
asleep(const volatile void *at, const char *what)
{
	if (bus.asleep++ < 12 || bus.asleep % 10000 == 0) {
		lx_tell("lx: THE RADIO DOES NOT ANSWER: +%#lx not %s (%llu times so far)\n",
		    (unsigned long)((const volatile u8 *)at - bus.registers), what, bus.asleep);
	}
}

static u32
radio_read32(const volatile void *at)
{
	u32 value = 0;

	if (refused(at)) {
		return (0);
	}
	bus.reads++;
	if (!lx_os_radio_read(at, &value)) {
		asleep(at, "read");
		return (0xffffffff);		/* (what the driver takes for a device that is not there: ce.c) */
	}
	return (value);
}

static void
radio_write32(u32 value, volatile void *at)
{
	if (refused(at)) {
		return;
	}
	bus.writes++;
	/* (what was written to a ring is in memory before the radio is told of it: the dsb before the write) */
	if (!lx_os_radio_write(at, value)) {
		asleep(at, "written");
	}
}

static void __iomem *
radio_registers(unsigned long long physical, unsigned long size)
{
	if (bus.registers == NULL) {
		bus.registers = lx_os_map_registers(physical, size);
	}
	return (bus.registers);
}

/* ---- interrupts that are not, and NAPI ------------------------------------------------------------------------ */

int
lkpi_request_irq(struct device *dev, unsigned int irq, irq_handler_t handler, irq_handler_t thread, unsigned long flags,
    const char *name, void *argument)
{
	return (0);
}

void
lkpi_free_irq(unsigned int irq, void *argument)
{
}

int
lkpi_enable_irq(unsigned int irq)
{
	bus.interrupts = true;
	return (0);
}

void
lkpi_disable_irq(unsigned int irq)
{
	bus.interrupts = false;
}

void
linuxkpi_netif_napi_add(struct net_device *dev, struct napi_struct *napi, int (*poll)(struct napi_struct *, int))
{
	napi->poll = poll;
	bus.napi = napi;
}

void
linuxkpi_netif_napi_del(struct napi_struct *napi)
{
	bus.napi = NULL;
}

void
linuxkpi_napi_enable(struct napi_struct *napi)
{
	bus.polls = true;
}

/* returns when the poll is not running */
void
linuxkpi_napi_synchronize(struct napi_struct *napi)
{
	mutex_lock(&bus.service);
	mutex_unlock(&bus.service);
}

void
linuxkpi_napi_disable(struct napi_struct *napi)
{
	bus.polls = false;
	linuxkpi_napi_synchronize(napi);
}

bool
linuxkpi_napi_schedule(struct napi_struct *napi)
{
	return (true);
}

bool
linuxkpi_napi_complete(struct napi_struct *napi)
{
	return (true);
}

bool
linuxkpi_napi_complete_done(struct napi_struct *napi, int done)
{
	return (true);
}

/* ---- the driver's bus file ------------------------------------------------------------------------------------- */

#undef ioread32
#undef iowrite32
#undef devm_ioremap
#define ioread32(at)			radio_read32(at)
#define iowrite32(value, at)		radio_write32(value, at)
#define devm_ioremap(dev, at, size)	radio_registers(at, size)
#undef device_get_match_data
#define device_get_match_data(dev)	(ath10k_snoc_dt_match[0].data)
#undef netif_threaded_enable
#define netif_threaded_enable(dev)	((void)(dev))
#undef dma_set_mask_and_coherent
#define dma_set_mask_and_coherent(dev, mask)	(0)

#include "snoc.c"
#include "mac.h"
#include "wmi.h"

static struct platform_device the_device;
static struct ath10k *volatile driver;		/* the driver, while it is up: between lx_start() and lx_stop() */

/* ---- in place of qmi.c ---------------------------------------------------------------------------------------- */

int
ath10k_qmi_init(struct ath10k *ar, u32 msa_size)
{
	return (0);
}

int
ath10k_qmi_deinit(struct ath10k *ar)
{
	return (0);
}

int
ath10k_qmi_wlan_enable(struct ath10k *ar, struct ath10k_qmi_wlan_enable_cfg *config, enum wlfw_driver_mode_enum_v01 mode,
    const char *version)
{
	static u32 pipes[CE_COUNT_MAX][5];
	struct lx_radio_pipes all = {
		.pipes = &pipes[0][0], .pipe_count = config->num_ce_tgt_cfg,
		.services = (const u32 *)config->ce_svc_cfg, .service_count = config->num_ce_svc_pipe_cfg,
		.shadows = (const u16 *)config->shadow_reg_cfg, .shadow_count = config->num_shadow_reg_cfg,
	};
	int ret;

	for (unsigned i = 0; i < config->num_ce_tgt_cfg && i < CE_COUNT_MAX; i++) {
		pipes[i][0] = __le32_to_cpu(config->ce_tgt_cfg[i].pipe_num);
		pipes[i][1] = __le32_to_cpu(config->ce_tgt_cfg[i].pipe_dir);
		pipes[i][2] = __le32_to_cpu(config->ce_tgt_cfg[i].nentries);
		pipes[i][3] = __le32_to_cpu(config->ce_tgt_cfg[i].nbytes_max);
		pipes[i][4] = __le32_to_cpu(config->ce_tgt_cfg[i].flags);
	}
	ret = lx_os_radio_mode(mode, &all);
	lx_tell("lx: the firmware is asked for mode %u (0: mission, 4: off): %d\n", mode, ret);
	bus.mission = ret == 0 && mode == QMI_WLFW_MISSION_V01;
	return (-ret);
}

int
ath10k_qmi_wlan_disable(struct ath10k *ar)
{
	int ret;

	bus.mission = false;
	ret = lx_os_radio_mode(QMI_WLFW_OFF_V01, NULL);
	lx_tell("lx: the firmware is asked for mode 4 (off): %d\n", ret);
	return (-ret);
}

int
ath10k_qmi_set_fw_log_mode(struct ath10k *ar, u8 mode)
{
	return (0);
}

/* ---- what the driver says ---------------------------------------------------------------------------------------- */

static void
driver_says(const char *kind, bool always, const char *format, va_list list)
{
	char line[320];
	size_t length;

	vsnprintf(line, sizeof(line), format, list);
	length = strlen(line);
	if (always) {
		lx_tell("ath10k%s: %s%s", kind, line, length != 0 && line[length - 1] == '\n' ? "" : "\n");
	} else {
		printf("ath10k%s: %s%s", kind, line, length != 0 && line[length - 1] == '\n' ? "" : "\n");
	}
}

void
ath10k_info(struct ath10k *ar, const char *format, ...)
{
	va_list list;

	va_start(list, format);
	driver_says("", false, format, list);
	va_end(list);
}

void
ath10k_warn(struct ath10k *ar, const char *format, ...)
{
	va_list list;

	va_start(list, format);
	driver_says(" WARNS", true, format, list);
	va_end(list);
}

void
ath10k_err(struct ath10k *ar, const char *format, ...)
{
	va_list list;

	va_start(list, format);
	driver_says(" ERROR", true, format, list);
	va_end(list);
}

void
__ath10k_dbg(struct ath10k *ar, enum ath10k_debug_mask mask, const char *format, ...)
{
	va_list list;

	if (!(ath10k_debug_mask & mask)) {
		return;
	}
	va_start(list, format);
	driver_says(" (debug)", false, format, list);
	va_end(list);
}

void
ath10k_dbg_dump(struct ath10k *ar, enum ath10k_debug_mask mask, const char *msg, const char *prefix, const void *buf, size_t len)
{
}

/* ---- the thread in place of the interrupts ------------------------------------------------------------------------- */

#define BUDGET	64

/*
 * The radio goes to sleep when its last interrupt has been dealt with, and a read of a copy engine's register
 * then is an SError, which is a panic (ce.c says so above ath10k_ce_engine_int_status_clear; seen on 2026-12-16,
 * with the station up and nothing to do). So the rings are looked at only while an engine's interrupt line is up,
 * as a handler would. Only while the driver starts, and if no line has ever been up, every engine is looked at as
 * if it had called: the firmware is awake then.
 */
static void
bus_looks(void *argument)
{
	unsigned long long enabled = 0;
	bool more = false;
	struct ath10k *ar = argument;
	struct ath10k_snoc *snoc = ath10k_snoc_priv(ar);
	unsigned long long said = lx_os_nanoseconds();

	bus.looks = true;
	while (bus.looking) {
		int done = 0;

		if (bus.polls && bus.interrupts && bus.mission) {
			mutex_lock(&bus.service);
			if (bus.polls && bus.interrupts && bus.mission && bus.napi != NULL) {
				unsigned lines = lx_os_radio_lines(0);

				if (enabled == 0) {
					enabled = lx_os_nanoseconds();
				}
				if (lines != 0 && bus.lines++ == 0) {
					lx_tell("lx: the radio's interrupt lines work (%#x up)\n", lines);
				} else if (lines == 0 && bus.lines == 0 && driver == NULL &&
				    lx_os_nanoseconds() - enabled > 20000000ull) {
					lines = (1u << CE_COUNT) - 1;
				}
				for (unsigned i = 0; i < CE_COUNT; i++) {
					if (lines & 1u << i) {
						set_bit(i, snoc->pending_ce_irqs);
					}
				}
				if (lines == 0 && !more) {
					mutex_unlock(&bus.service);
					lx_pause_ms(1);
					continue;
				}
				done = bus.napi->poll(bus.napi, BUDGET);
				bus.rounds++;
				bus.busy += done > 0;
				more = done >= BUDGET;
			}
			mutex_unlock(&bus.service);
		}
		if (lx_os_nanoseconds() - said > 300000000000ull) {	/* every five minutes: how the station and memory stand */
			said = lx_os_nanoseconds();
			lx_station_say();
			lx_memory_say();
		}
		if (done < BUDGET) {
			lx_pause_ms(bus.polls ? 1 : 10);
		}
	}
	bus.looks = false;
}

/* ---- what the firmware has said of the radio ------------------------------------------------------------------------ */

static void
say_radio(struct ath10k *ar)
{
	lx_tell("lx: THE FIRMWARE SAYS OF THE RADIO: firmware %#x, %u chains (tx %#x rx %#x), power %u..%u, phy %#x, HT %#x, VHT %#x, "
	    "regulatory domain %#x, 5 GHz %u..%u MHz, %u stations at most; its address %02x:%02x:%02x:XX:XX:XX\n", ar->fw_version_major,
	    ar->num_rf_chains, ar->cfg_tx_chainmask, ar->cfg_rx_chainmask, ar->hw_min_tx_power, ar->hw_max_tx_power,
	    ar->phy_capability, ar->ht_cap_info, ar->vht_cap_info, ar->hw_eeprom_rd, ar->low_5ghz_chan, ar->high_5ghz_chan,
	    ar->max_num_stations, ar->mac_addr[0], ar->mac_addr[1], ar->mac_addr[2]);
}

/* ---- the entries ----------------------------------------------------------------------------------------------------- */

int
lx_start(void)
{
	static struct device_node node;
	struct ath10k *ar;
	unsigned long long began;
	int ret;

	if (driver != NULL) {
		return (EBUSY);
	}
	if (lx_prepare() != 0) {
		lx_tell("lx: no thread, or no memory the radio can be given\n");
		return (ENOMEM);
	}
	ath10k_debug_mask = lx_os_option("wifi_debug") != 0 ? lx_os_option("wifi_debug") : lx_os_option("wifi_quiet") ? 0 :
	    ATH10K_DBG_BOOT | ATH10K_DBG_MAC | ATH10K_DBG_WMI | ATH10K_DBG_HTC | ATH10K_DBG_REGULATORY;
	ath10k_frame_mode = ATH10K_HW_TXRX_ETHERNET;	/* what we send goes to the firmware as Ethernet frames (lx_80211.c) */
	mutex_init(&bus.service);
	the_device.name = "wifi";
	the_device.dev.of_node = &node;
	the_device.dev.kobj.name = "wifi";
	if ((ret = ath10k_snoc_probe(&the_device)) != 0) {
		lx_tell("lx: the driver is not set up: %d\n", ret);
		return (-ret);
	}
	ar = platform_get_drvdata(&the_device);
	lx_os_radio_lines(1);
	bus.looking = true;
	if (lx_os_thread("wifi-rings", bus_looks, ar) != 0) {
		bus.looking = false;
		ath10k_snoc_remove(&the_device);
		return (ENOMEM);
	}
	lx_tell("lx: the driver is set up; the firmware is ready: the driver is told so\n");

	/* (qmi.c says this when the firmware does; the rest is done by work of core.c's, which starts the firmware twice) */
	began = lx_os_nanoseconds();
	ret = ath10k_snoc_fw_indication(ar, ATH10K_QMI_EVENT_FW_READY_IND);
	while (ret == 0 && !test_bit(ATH10K_FLAG_CORE_REGISTERED, &ar->dev_flags) && lx_os_nanoseconds() - began < 60000000000ull) {
		lx_pause_ms(10);
		if (!work_busy(&ar->register_work)) {
			break;			/* over: it went well if the flag is there now */
		}
	}
	cancel_work_sync(&ar->register_work);
	lx_tell("lx: %llu ms after its start the driver %s (%llu reads and %llu writes of the radio's registers)\n",
	    (lx_os_nanoseconds() - began) / 1000000ull, test_bit(ATH10K_FLAG_CORE_REGISTERED, &ar->dev_flags) ?
	    "IS UP and has registered its radio" : "HAS NOT COME UP", bus.reads, bus.writes);
	if (!test_bit(ATH10K_FLAG_CORE_REGISTERED, &ar->dev_flags)) {
		bus.mission = false;
		return (EIO);
	}
	say_radio(ar);
	if (bus.lines == 0) {
		lx_tell("lx: THE RADIO'S INTERRUPT LINES ARE NEVER UP: nothing more will be heard from it\n");
	}

	driver = ar;
	if (lx_os_option("wifi_station")) {
		if ((ret = lx_station_offer()) == 0) {
			return (0);
		}
	} else if (lx_os_option("wifi_join")) {
		if ((ret = lx_station_join()) == 0) {
			return (0);
		}
	} else {
		ret = lx_os_option("wifi_scan") ? lx_station_scan() : 0;
	}
	lx_stop();
	return (ret);
}

int
lx_prepare(void)
{
	return (lx_base_init() != 0 || lx_pool_init() != 0 ? ENOMEM : 0);
}

/* The network left, and the radio stopped; the driver itself stays (its work for lx_start() is done once in a run). */
void
lx_stop(void)
{
	if (driver == NULL) {
		return;
	}
	driver = NULL;
	lx_station_withdraw();
	lx_station_leave();
	lx_tell("lx: the radio is stopped (%llu looks at its rings, %llu found something)\n", bus.rounds, bus.busy);
}

int
lx_transmit(const unsigned char *frame, unsigned long length)
{
	return (driver != NULL ? lx_station_send(frame, length) : ENETDOWN);
}
