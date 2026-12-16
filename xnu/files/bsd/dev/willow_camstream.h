/*
 * WillowCam, step 2: pictures. Part of willow_camera.c (its pins, its I2C, its clocks), which includes this.
 *
 * /dev/redwood-camera for willow, the interface of sys/redwood_camera.h: what libredwood-media.dylib in mediaserverd
 * makes iOS's back camera of, so that the system's own Camera app (and every other) gets these frames.
 *
 * The way of a frame: the sensor (OV8856, socket 3) -> four D-PHY lanes -> CSIPHY2 -> CSID0 (takes the packets apart)
 * -> ISPIF (who gets which) -> VFE0's raw output RDI0 -> write master 0 -> the SMMU -> the memory. The same blocks as
 * the Snapdragon 660's; the registers are named as in Linux's description of those (camss), the addresses, quality of
 * service and bus settings are those of the phone's own device tree.
 *
 * Nothing runs until somebody reads the device, and 3 s after the last read everything is off again. No interrupt: the
 * VFE's status is looked at every 2 ms.
 *
 *   kern.redwood.willow_cam_source   0 the sensor, 1 the CSID's test pattern (everything but the sensor and its
 *                                    lanes), 2 a chart drawn by the processor (nothing of the cameras is touched)
 *   kern.redwood.willow_cam_mode     which of the table's modes (0: the first)
 *   kern.redwood.willow_cam_select   the level of GPIO 123, "cam_sel": CSIPHY2 is shared with socket 2
 *   kern.redwood.willow_cam_tweak    "address=value ..." in hex: registers of the camera blocks written last of all
 *                                    before the sensor starts (for trying things without a new kernel)
 *
 * The sensor's registers come from a text file (tools/willow-camtable.py makes it): the one in
 * /private/var/mobile/Library/Willow if there is one, else /redwood/fw's. Lines: "mode width height bayer lanes mbps
 * frame_lines line_ns", then "r register value" in hex and "w milliseconds".
 */
#include <kern/thread.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <vm/vm_kern.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <sys/redwood_audio.h>
#include <sys/redwood_camera.h>

extern kern_return_t thread_terminate(thread_t thread);
extern lck_mtx_t redwood_smmu_lock;
extern uint64_t kvtophys(vm_offset_t va);       /* pmap_paddr_t */

/* ---- the sensor's table ---- */

#define TABLE_NAME              "camera-ov8856.tab"
#define TABLE_REGS              1200
#define OV_ADDRESS              0x10
#define OV_SOCKET               3
#define OV_GAIN_UNITY           128
#define OV_GAIN_MAX             2047
#define OV_FRAME_LINES_MAX      0x7fff
#define OV_MARGIN               6

struct cam_mode {
	uint32_t width, height, bayer, lanes, mbps, frame_lines, line_ns, first, count;
};
static struct cam_mode table_modes[4];
static unsigned table_mode_count, table_reg_count;
static struct { uint16_t reg; uint8_t value, wait; } table_regs[TABLE_REGS];
static const struct cam_mode chart_mode = { 1632, 1224, 3, 4, 360, 2482, 13430, 0, 0 };

static char *
table_file(const char *path, size_t *size)
{
	vfs_context_t context = vfs_context_kernel();
	vnode_t vnode = NULLVP;
	char *data = NULL;
	int left = 0;

	if (vnode_open(path, FREAD, 0, 0, &vnode, context) != 0) {
		return NULL;
	}
	*size = 64 * 1024;
	data = kalloc_data(*size, Z_WAITOK | Z_ZERO);
	if (data != NULL && vn_rdwr(UIO_READ, vnode, data, (int)*size - 1, 0, UIO_SYSSPACE, 0, vfs_context_ucred(context), &left,
	    vfs_context_proc(context)) != 0) {
		kfree_data(data, *size);
		data = NULL;
	}
	vnode_close(vnode, FREAD, context);
	return data;
}

static bool
table_load(void)
{
	size_t size = 0;
	const char *from = "/private/var/mobile/Library/Willow/" TABLE_NAME;
	char *data = table_file(from, &size), *text;

	if (data == NULL) {
		from = "/redwood/fw/" TABLE_NAME;
		data = table_file(from, &size);
	}
	table_mode_count = table_reg_count = 0;
	if (data == NULL) {
		printf("willow: cam: no %s: the sensor cannot be set up\n", TABLE_NAME);
		return false;
	}
	for (text = data; *text != 0;) {
		char *end = text;
		unsigned a = 0, b = 0;
		struct cam_mode m = { 0 };

		while (*end != 0 && *end != '\n') {
			end++;
		}
		bool last = *end == 0;
		*end = 0;
		if (sscanf(text, "mode %u %u %u %u %u %u %u", &m.width, &m.height, &m.bayer, &m.lanes, &m.mbps, &m.frame_lines,
		    &m.line_ns) == 7) {
			if (table_mode_count < 4 && m.width % 4 == 0 && m.width >= 64 && m.width <= 4096 && m.height >= 64 &&
			    m.height <= 3072 && m.bayer < 4 && (m.lanes == 2 || m.lanes == 4) && m.mbps >= 80 && m.mbps <= 1500 &&
			    m.frame_lines > m.height && m.frame_lines <= OV_FRAME_LINES_MAX && m.line_ns != 0) {
				m.first = table_reg_count;
				table_modes[table_mode_count++] = m;
			} else {
				printf("willow: cam: a mode the driver does not take: %s\n", text);
				break;
			}
		} else if (table_mode_count > 0 && table_reg_count < TABLE_REGS && sscanf(text, "r %x %x", &a, &b) == 2) {
			table_regs[table_reg_count].reg = (uint16_t)a;
			table_regs[table_reg_count].value = (uint8_t)b;
			table_regs[table_reg_count++].wait = 0;
			table_modes[table_mode_count - 1].count++;
		} else if (table_reg_count > 0 && sscanf(text, "w %u", &a) == 1) {
			table_regs[table_reg_count - 1].wait = (uint8_t)(a > 200 ? 200 : a);
		}
		if (last) {
			break;
		}
		text = end + 1;
	}
	kfree_data(data, size);
	printf("willow: cam: %s: %u modes, %u registers\n", from, table_mode_count, table_reg_count);
	return table_mode_count > 0;
}

/* ---- the state ---- */

#define PLACES                  4
#define PLACE_SPARE             0x10000         /* after each place, should a frame be longer than it says */
#define IDLE_MS                 3000

enum { PLACE_FREE, PLACE_WRITING, PLACE_READY, PLACE_READING };

LCK_GRP_DECLARE(stream_group, "willow camera");
LCK_MTX_DECLARE(stream_lock, &stream_group);

static struct {
	int             state;
	uint64_t        sequence, time;
	uint32_t        lines, gain, frame_lines;
} place[PLACES];
static struct { bool pending; uint32_t lines, gain, frame_lines; } ask;
static struct { uint32_t lines, gain, frame_lines; } now;
static const struct cam_mode *mode = &chart_mode;
static volatile bool stream_open, stream_wanted, stream_on, stream_broken;
static uint64_t frames_done, frames_given, frames_late, last_read;
static vm_offset_t ring, ring_tables;
static uint64_t ring_bytes, ring_place, ring_table_bytes;
static int cam_source, cam_mode_n, cam_select = 1;
static char cam_tweak[512];

static uint64_t
stream_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static uint32_t
mode_stride(void)
{
	return mode->width * 5 / 4;
}

static bool
ring_up(void)
{
	ring_place = round_page(mode_stride() * mode->height) + PLACE_SPARE;
	ring_bytes = PLACES * ring_place;
	if (kmem_alloc(kernel_map, &ring, ring_bytes, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("willow: cam: no memory for %u frames (%llu KB)\n", PLACES, ring_bytes >> 10);
		ring = 0;
		return false;
	}
	for (vm_offset_t at = ring; at < ring + ring_bytes; at += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (at));
	}
	__builtin_arm_dsb(15);
	return true;
}

static void
ring_down(void)
{
	if (ring_tables != 0) {
		kmem_free(kernel_map, ring_tables, ring_table_bytes);
		ring_tables = 0;
	}
	if (ring != 0) {
		kmem_free(kernel_map, ring, ring_bytes);
		ring = 0;
	}
}

static inline uint32_t
rd(vm_offset_t at)
{
	return *(volatile uint32_t *)at;
}

static inline void
wr(vm_offset_t at, uint32_t value)
{
	*(volatile uint32_t *)at = value;
	__builtin_arm_dsb(15);
}

/*
 * ---- the SMMU (apps-smmu@c600000): the ring alone, at RING_ADDRESS ----
 *
 * The VFE's streams exactly as the device tree has them: 0x420, and 0x421 with mask 2 (0x421 and 0x423). One match for
 * all four, 0x420 with mask 3, was refused (read back as 0, 2026-12-16): Qualcomm's hypervisor looks at who may have what,
 * and 0x422 is not on the list.
 */

#define SMMU_PHYS               0x0c600000UL
#define SMMU_SIZE               0x80000UL
#define SMMU_PAGE               0x1000UL
#define VFE_STREAMS             2
#define RING_ADDRESS            0x40000000ull
#define SMR_AT(n)               (smmu + 0x800 + 4 * (n))        /* bit 31 valid, [30:16] mask, [14:0] stream */
#define S2CR_AT(n)              (smmu + 0xc00 + 4 * (n))        /* [17:16] 0 translate 1 bypass 2 fault, [7:0] context */
#define PTE_FLAGS               (3ull | 1ull << 6 | 2ull << 8 | 1ull << 10 | 1ull << 11)        /* a page, uncached, writable */
#define FSR_ALL                 0xc00001feu

static vm_offset_t smmu, smmu_context;
static const struct { uint32_t id, mask; } vfe_streams[VFE_STREAMS] = { { 0x420, 0 }, { 0x421, 2 } };
static uint32_t smmu_match[VFE_STREAMS], smmu_context_n;
static bool smmu_ours;

static bool
smmu_write(vm_offset_t at, uint32_t value, uint32_t check)
{
	wr(at, value);
	if ((rd(at) & check) != (value & check)) {
		printf("willow: cam: SMMU %#lx <- %#x, but it reads %#x\n", at - smmu, value, rd(at));
		return false;
	}
	return true;
}

static bool
smmu_up_locked(void)
{
	bool used[256] = { false };
	uint32_t idr0, idr1, value, pages, matches = 0, n, thirds = (uint32_t)((ring_bytes + 0x1fffff) >> 21);
	uint64_t *root, *second, table;

	if (smmu == 0 && (smmu = ml_io_map(SMMU_PHYS, SMMU_SIZE)) == 0) {
		return false;
	}
	if (!willow_try_read32((volatile uint32_t *)(smmu + 0x20), &idr0) || !willow_try_read32((volatile uint32_t *)(smmu + 0x24), &idr1)) {
		printf("willow: cam: the SMMU DOES NOT ANSWER\n");
		return false;
	}
	pages = 2u << (idr1 >> 28 & 7);
	if (idr1 >> 31 || 2 * pages * SMMU_PAGE != SMMU_SIZE) {
		printf("willow: cam: the SMMU's layout (IDR1 %#x) is not the one known here\n", idr1);
		return false;
	}
	for (n = 0; n < (idr0 & 0xff); n++) {
		uint32_t smr = rd(SMR_AT(n));

		if (smr >> 31) {
			used[rd(S2CR_AT(n)) & 0xff] = true;
			for (unsigned i = 0; i < VFE_STREAMS; i++) {
				if ((((smr & 0x7fff) ^ vfe_streams[i].id) & ~((smr >> 16 & 0x7fff) | vfe_streams[i].mask)) == 0) {
					printf("willow: cam: SMMU match %u (%#x, %#x) is somebody's for the VFE's streams\n", n, smr,
					    rd(S2CR_AT(n)));
					return false;
				}
			}
		} else if (matches < VFE_STREAMS) {
			smmu_match[matches++] = n;
		}
	}
	for (n = 0; n < (idr1 & 0xff); n++) {           /* a context no stream uses, that answers and is off */
		if (!used[n] && willow_try_read32((volatile uint32_t *)(smmu + (pages + n) * SMMU_PAGE), &value) && (value & 1) == 0) {
			break;
		}
	}
	if (matches < VFE_STREAMS || n >= (idr1 & 0xff)) {
		printf("willow: cam: the SMMU has no match register or context left\n");
		return false;
	}
	smmu_context_n = n;
	smmu_context = smmu + (pages + n) * SMMU_PAGE;

	ring_table_bytes = round_page((2 + thirds) * 4096);
	if (kmem_alloc(kernel_map, &ring_tables, ring_table_bytes, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		ring_tables = 0;
		return false;
	}
	root = (uint64_t *)ring_tables;
	second = (uint64_t *)(ring_tables + 4096);
	root[RING_ADDRESS >> 30 & 0x1ff] = kvtophys((vm_offset_t)second) | 3;
	for (uint32_t t = 0; t < thirds; t++) {
		uint64_t *third = (uint64_t *)(ring_tables + (2 + t) * 4096);

		second[(RING_ADDRESS >> 21 & 0x1ff) + t] = kvtophys((vm_offset_t)third) | 3;
		for (uint32_t p = 0; p < 512 && t * 512 + p < (uint32_t)(ring_bytes >> 12); p++) {
			third[p] = kvtophys(ring + 4096ull * (t * 512 + p)) | PTE_FLAGS;
		}
	}
	for (vm_offset_t at = ring_tables; at < ring_tables + ring_table_bytes; at += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (at));
	}
	__builtin_arm_dsb(15);
	table = kvtophys(ring_tables) | (uint64_t)n << 48;
	if (!smmu_write(smmu_context, 0, 1) || !smmu_write(smmu + SMMU_PAGE + 0x800 + 4 * n, 1, 1) ||
	    !smmu_write(smmu + SMMU_PAGE + 4 * n, 1u << 16 | 3u << 8 | 0xfu << 12, 0x30000) ||
	    !smmu_write(smmu_context + 0x10, 1u | 1u << 4 | 7u << 15, 0) ||
	    !smmu_write(smmu_context + 0x30, 25u | 1u << 8 | 1u << 10 | 3u << 12 | 1u << 23, ~0u) ||
	    !smmu_write(smmu_context + 0x20, (uint32_t)table, ~0u) || !smmu_write(smmu_context + 0x24, (uint32_t)(table >> 32), ~0u) ||
	    !smmu_write(smmu_context + 0x28, 0, ~0u) || !smmu_write(smmu_context + 0x2c, 0, ~0u) ||
	    !smmu_write(smmu_context + 0x38, 0xf404ff44, ~0u) || !smmu_write(smmu_context + 0x3c, 0, ~0u)) {
		return false;
	}
	wr(smmu_context + 0x58, FSR_ALL);
	wr(smmu_context + 0x610, n);
	wr(smmu_context + 0x7f0, 1);
	for (unsigned tries = 0; rd(smmu_context + 0x7f4) & 1; tries++) {
		if (tries > 1000) {
			printf("willow: cam: the SMMU does not finish forgetting\n");
			return false;
		}
		half_bit();
	}
	smmu_ours = true;
	/* (bit 8: a context that has refused something goes on serving the rest) */
	if (!smmu_write(smmu_context, 1u | 1u << 1 | 1u << 2 | 1u << 5 | 1u << 8 | 1u << 12, 1)) {
		return false;
	}
	for (unsigned i = 0; i < VFE_STREAMS; i++) {
		if (!smmu_write(S2CR_AT(smmu_match[i]), n, 0x300ff) ||
		    !smmu_write(SMR_AT(smmu_match[i]), 1u << 31 | vfe_streams[i].mask << 16 | vfe_streams[i].id, ~0u)) {
			return false;
		}
	}
	return true;
}

static bool
smmu_up(void)
{
	bool good;

	lck_mtx_lock(&redwood_smmu_lock);
	good = smmu_up_locked();
	lck_mtx_unlock(&redwood_smmu_lock);
	if (good) {
		printf("willow: cam: SMMU: matches %u and %u, context %u: %llu KB for the VFE\n", smmu_match[0], smmu_match[1], smmu_context_n,
		    ring_bytes >> 10);
	}
	return good;
}

static void
smmu_down(void)
{
	if (smmu_ours) {
		lck_mtx_lock(&redwood_smmu_lock);
		for (unsigned i = 0; i < VFE_STREAMS; i++) {
			wr(SMR_AT(smmu_match[i]), 0);
			wr(S2CR_AT(smmu_match[i]), 2u << 16);
		}
		wr(smmu_context, 0);
		lck_mtx_unlock(&redwood_smmu_lock);
		smmu_ours = false;
	}
}

/* ---- the blocks ---- */

#define GCC_HIGH                0x79000         /* mapped apart: the votes */
#define THROTTLE_VOTE           0x79004         /* bit 26 the real-time one, 27 the other */
#define TBU_RT_GDSC             0x80074         /* the SMMU's part on the real-time side: the display's too */
#define CAMSS_PHYS              0x05c00000UL
#define CAMSS_SIZE              0x44000UL
#define CSIPHY_PHYS             0x01628000UL
#define CSIPHY_SIZE             0x3000UL
#define CSIPHY2                 (csiphy + 0x2000)
#define VFE                     (camss + 0x10000)
#define CSID                    (camss + 0x30000)
#define ISPIF                   (camss + 0x31000)
#define VBIF                    (camss + 0x40000)
#define GPLL0_BY_3              (1u << 8 | 5u)  /* 600 MHz / 3: 200 MHz */

static const struct { const char *name; uint32_t at, config; } stream_sources[] = {
	{ "camss_ahb", 0x56088, 0 }, { "csiphy", 0x55000, GPLL0_BY_3 }, { "csi0", 0x55030, GPLL0_BY_3 },
	{ "csi2phytimer", 0x53044, GPLL0_BY_3 }, { "vfe0", 0x54010, GPLL0_BY_3 },
};
static const struct { const char *name; uint32_t at; } stream_clocks[] = {
	{ "camss_top_ahb", 0x560a0 }, { "camera_ahb", 0x17008 }, { "camera_xo", 0x17028 }, { "ahb2phy_csi", 0x1d004 },
	{ "ispif_ahb", 0x540a4 }, { "csiphy2", 0x55020 }, { "csi2phytimer", 0x5305c }, { "cphy_csid0", 0x5504c },
	{ "csi0_ahb", 0x55050 }, { "csi0", 0x55048 }, { "csi0pix", 0x55060 }, { "csi0rdi", 0x55058 },
	{ "vfe0_ahb", 0x54034 }, { "vfe0", 0x54028 }, { "vfe0_stream", 0x54030 }, { "csi_vfe0", 0x54074 },
	{ "vfe_vbif_ahb", 0x5408c }, { "vfe_vbif_axi", 0x54090 },
};

static vm_offset_t gcc_high, camss, csiphy;
static uint32_t sources_kept[COUNT(stream_sources)], clocks_kept[COUNT(stream_clocks)], votes_kept;
static bool blocks_on, top_ours, vfe_ours, vfe_running;

static bool
wait_for(vm_offset_t at, uint32_t mask, uint32_t value, unsigned ms)
{
	for (unsigned i = 0; i <= ms; i++) {
		if ((rd(at) & mask) == value) {
			return true;
		}
		IOSleep(1);
	}
	return false;
}

static bool
blocks_up(void)
{
	uint32_t value;

	if (gcc_high == 0) {
		gcc_high = ml_io_map(GCC_PHYS + GCC_HIGH, 0x8000);
		camss = ml_io_map(CAMSS_PHYS, CAMSS_SIZE);
		csiphy = ml_io_map(CSIPHY_PHYS, CSIPHY_SIZE);
	}
	if (gcc_high == 0 || camss == 0 || csiphy == 0) {
		return false;
	}
	for (unsigned i = 0; i < COUNT(stream_sources); i++) {
		sources_kept[i] = gcc_rd(stream_sources[i].at + 4);
		gcc_wr(stream_sources[i].at + 4, stream_sources[i].config);
		gcc_wr(stream_sources[i].at, gcc_rd(stream_sources[i].at) | 1);
	}
	for (unsigned i = 0; i < COUNT(stream_clocks); i++) {
		clocks_kept[i] = gcc_rd(stream_clocks[i].at);
	}
	blocks_on = true;
	value = rd(gcc_high + TBU_RT_GDSC - GCC_HIGH);
	if ((value & (1u << 31)) == 0) {
		printf("willow: cam: the SMMU's real-time part was off (%#x): on\n", value);
		wr(gcc_high + TBU_RT_GDSC - GCC_HIGH, value & ~1u);
		(void)wait_for(gcc_high + TBU_RT_GDSC - GCC_HIGH, 1u << 31, 1u << 31, 5);
	}
	votes_kept = rd(gcc_high + THROTTLE_VOTE - GCC_HIGH);
	wr(gcc_high + THROTTLE_VOTE - GCC_HIGH, votes_kept | 1u << 26 | 1u << 27);
	if (!block_domain("camss_top", CAMSS_TOP_GDSC, &top_ours) || !block_domain("camss_vfe0", CAMSS_VFE0_GDSC, &vfe_ours)) {
		return false;
	}
	for (unsigned i = 0; i < COUNT(stream_clocks); i++) {
		gcc_wr(stream_clocks[i].at, clocks_kept[i] | 1);
		if (!gcc_wait(stream_clocks[i].at, 1u << 31, 0)) {
			printf("willow: cam: the clock %s DOES NOT RUN (%#x)\n", stream_clocks[i].name, gcc_rd(stream_clocks[i].at));
		}
	}
	for (unsigned i = 0; i < COUNT(stream_sources); i++) {
		if (!gcc_wait(stream_sources[i].at, 1, 0)) {
			printf("willow: cam: the clock source %s does not take its setting (%#x)\n", stream_sources[i].name,
			    gcc_rd(stream_sources[i].at));
		}
	}
	IOSleep(1);
	if (!willow_try_read32((volatile uint32_t *)VFE, &value) || !willow_try_read32((volatile uint32_t *)CSID, &value) ||
	    !willow_try_read32((volatile uint32_t *)ISPIF, &value) || !willow_try_read32((volatile uint32_t *)VBIF, &value) ||
	    !willow_try_read32((volatile uint32_t *)CSIPHY2, &value)) {
		printf("willow: cam: a part of the camera block DOES NOT ANSWER\n");
		return false;
	}
	return true;
}

static void
blocks_down(void)
{
	if (!blocks_on) {
		return;
	}
	for (unsigned i = COUNT(stream_clocks); i-- > 0;) {
		gcc_wr(stream_clocks[i].at, clocks_kept[i]);
	}
	if (vfe_ours) {
		gcc_wr(CAMSS_VFE0_GDSC, gcc_rd(CAMSS_VFE0_GDSC) | 1);
	}
	if (top_ours) {
		gcc_wr(CAMSS_TOP_GDSC, gcc_rd(CAMSS_TOP_GDSC) | 1);
	}
	top_ours = vfe_ours = false;
	wr(gcc_high + THROTTLE_VOTE - GCC_HIGH, votes_kept);
	for (unsigned i = COUNT(stream_sources); i-- > 0;) {
		gcc_wr(stream_sources[i].at + 4, sources_kept[i]);
		gcc_wr(stream_sources[i].at, gcc_rd(stream_sources[i].at) | 1);
	}
	blocks_on = false;
}

#define VFE_WM0_PING            0x0a4
#define VFE_WM0_PONG            0x0ac

static bool
vfe_up(uint32_t ping, uint32_t pong)
{
	wr(VFE + 0x05c, 1u << 31);
	wr(VFE + 0x018, 0x3ff);                         /* everything reset */
	if (!wait_for(VFE + 0x06c, 1u << 31, 1u << 31, 20)) {
		printf("willow: cam: the VFE does not finish its reset (status %#x %#x)\n", rd(VFE + 0x06c), rd(VFE + 0x070));
		return false;
	}
	wr(VFE + 0x064, ~0u);
	wr(VFE + 0x068, ~0u);
	wr(VFE + 0x058, 1);
	wr(VBIF + 0x124, 0x3);                          /* the bus, as the device tree has it: vbif, qos, ds */
	wr(VBIF + 0x0ac, 0x40);
	wr(VBIF + 0x0d0, 0x1010);
	wr(VFE + 0x05c, 1u << 31 | 1u << 8 | 1u << 5);  /* reset done, write master 0 done, RDI0's registers taken */
	wr(VFE + 0x060, 1u << 29 | 1u << 9 | 1u << 8 | 1u << 7);        /* a frame starts, overflow, halted, violation */
	wr(VFE + 0x084, 0x101);
	for (uint32_t at = 0x404; at <= 0x420; at += 4) {
		wr(VFE + at, 0xfff8fff8);
	}
	for (uint32_t at = 0x424; at <= 0x460; at += 4) {
		wr(VFE + at, 0xcccc0011);
	}
	wr(VFE + 0x464, 0x110);

	wr(VFE + VFE_WM0_PING, ping);
	wr(VFE + VFE_WM0_PONG, pong);
	wr(VFE + 0x0b4, 1u << 1 | 31u << 2);            /* whole frames; a pattern of 32 frames ... */
	wr(VFE + 0x0c4, ~0u);                           /* ... none of them left out */
	wr(VFE + 0x0c8, ~0u);
	wr(VFE + 0x0b8, 682);                           /* its third of the buffer, from 0 */
	wr(VFE + 0x46c, 1u << 2 | 3u);                  /* RDI0: on, MIPI, CID 0 */
	wr(VFE + 0x090, 0xcu << 8);                     /* write master 0 takes RDI0 */
	wr(VFE + 0xcec, 2);                             /* on */
	wr(VFE + 0x080, 1);                             /* the addresses taken */
	wr(VFE + 0x4ac, 1u << 1);                       /* and all of it from the next frame on */
	vfe_running = true;
	return true;
}

/* The VFE's bus at rest: only then may the power go. */
static bool
vfe_down(void)
{
	if (!vfe_running) {
		return true;
	}
	wr(ISPIF + 0x248, 0xfffffcff);                  /* RDI0 off at the end of this frame */
	if (!wait_for(ISPIF + 0x2d0, 0xf, 0xf, 120)) {
		wr(ISPIF + 0x248, 0xfffffeff);          /* at once, then */
		IOSleep(2);
	}
	wr(VFE + 0xcec, 1);
	wr(VFE + 0x4ac, 1u << 1);
	wr(VFE + 0x068, 1u << 8);
	wr(VFE + 0x058, 1);
	wr(VFE + 0x400, 1);
	if (!wait_for(VFE + 0x070, 1u << 8, 1u << 8, 100)) {
		printf("willow: cam: the VFE's bus DOES NOT STOP (status %#x %#x): its power stays on, no more pictures in this run\n",
		    rd(VFE + 0x06c), rd(VFE + 0x070));
		return false;
	}
	vfe_running = false;
	return true;
}

static void
csid_up(bool pattern)
{
	wr(CSID + 0x010, 0x7fff);
	if (!wait_for(CSID + 0x06c, 1u << 11, 1u << 11, 10)) {
		printf("willow: cam: the CSID says nothing of its reset (status %#x)\n", rd(CSID + 0x06c));
	}
	wr(CSID + 0x064, ~0u);
	wr(CSID + 0x068, ~0u);
	if (pattern) {
		wr(CSID + 0x0ac, 0x7fu << 24 | 0x3ffu << 13);
		wr(CSID + 0x0b4, mode_stride() << 16 | mode->height);
		wr(CSID + 0x0b8, 0x2b);
		wr(CSID + 0x0bc, 0);                    /* counting up */
	} else {
		wr(CSID + 0x004, (mode->lanes - 1) | (mode->lanes == 4 ? 0x3210u : 0x10u) << 4);
		wr(CSID + 0x008, 2u << 17 | 9u);        /* from CSIPHY2 */
	}
	wr(CSID + 0x014, 0x2b);                         /* virtual channel 0's RAW10 is CID 0 */
	wr(CSID + 0x024, 1u | 2u | 2u << 4);            /* ... to the ISPIF and raw to RDI, 10 bits */
}

static bool
ispif_up(void)
{
	wr(camss + 0x020, rd(camss + 0x020) & ~0xfu);   /* CSID0's clock for VFE0's pixels and RDI0 */
	wr(camss + 0x028, rd(camss + 0x028) & ~0xfu);
	if ((rd(ISPIF + 0x2d0) & 0xf) != 0xf) {
		printf("willow: cam: the ISPIF's RDI0 is busy (%#x)\n", rd(ISPIF + 0x2d0));
	}
	wr(ISPIF + 0x244, rd(ISPIF + 0x244) & ~0x30u);
	wr(ISPIF + 0x264, 1);
	wr(ISPIF + 0x208, 0x02492000);
	wr(ISPIF + 0x230, 0x02492000);
	wr(ISPIF + 0x01c, 1);
	wr(ISPIF + 0x248, 0xfffffdff);                  /* RDI0 on from the next frame's start */
	return true;
}

static void
csiphy_up(void)
{
	uint32_t ui = 1000000 / mode->mbps, settle = (85000 + 6 * ui) / 5000 - 6, on = 1u << 7;        /* (a 200 MHz timer) */

	wr(camss + 0x128, 0);                           /* CSIPHY2 to CSID0 */
	wr(CSIPHY2 + 0x800, 1);
	IOSleep(6);
	wr(CSIPHY2 + 0x800, 0);
	for (uint32_t i = 0; i < mode->lanes; i++) {
		on |= 1u << (2 * i);
	}
	wr(CSIPHY2 + 0x814, on);
	wr(CSIPHY2 + 0x818, 1);
	wr(CSIPHY2 + 0x81c, 2);
	wr(CSIPHY2 + 0x800, 0);
	for (uint32_t i = 0; i <= mode->lanes; i++) {
		vm_offset_t lane = CSIPHY2 + 0x100 * (i == mode->lanes ? 7 : 2 * i);

		wr(lane + 0x00, 0xd7);
		wr(lane + 0x04, 0x08);
		wr(lane + 0x08, settle);
		wr(lane + 0x10, 0x52);
		wr(lane + 0x2c, 0x01);
		wr(lane + 0x30, 0x02);
		wr(lane + 0x34, 0x03);
		wr(lane + 0x38, 0x01);
		wr(lane + 0x1c, 0x0a);
		wr(lane + 0x3c, 0xb8);
	}
	wr(CSIPHY2 + 0x700, 0xc0);                      /* the clock's lane */
	wr(CSIPHY2 + 0x70c, 0xa5);
	wr(CSIPHY2 + 0x728, 0x04);
	for (uint32_t i = 11; i < 22; i++) {
		wr(CSIPHY2 + 0x800 + 4 * i, 0);
	}
	printf("willow: cam: CSIPHY2: %u lanes of %u Mbit/s, settle %u\n", mode->lanes, mode->mbps, settle);
}

/* what the blocks say of themselves: where a frame that does not come is lost */
static void
blocks_say(const char *when)
{
	printf("willow: cam: %s: VFE status %#x %#x violation %#x, ping/pong %#x, camss 0x20 %#x 0x28 %#x 0x128 %#x\n", when,
	    rd(VFE + 0x06c), rd(VFE + 0x070), rd(VFE + 0x07c), rd(VFE + 0x338), rd(camss + 0x020), rd(camss + 0x028), rd(camss + 0x128));
	printf("willow: cam: %s: CSID status %#x (control %#x %#x, lut %#x, cfg %#x); packets %#x %#x %#x\n", when, rd(CSID + 0x06c),
	    rd(CSID + 0x004), rd(CSID + 0x008), rd(CSID + 0x014), rd(CSID + 0x024), rd(CSID + 0x070), rd(CSID + 0x074), rd(CSID + 0x078));
	printf("willow: cam: %s: ISPIF status %#x %#x %#x, RDI0 %#x, input %#x, CID %#x\n", when, rd(ISPIF + 0x21c), rd(ISPIF + 0x220),
	    rd(ISPIF + 0x224), rd(ISPIF + 0x2d0), rd(ISPIF + 0x244), rd(ISPIF + 0x264));
	printf("willow: cam: %s: CSIPHY2 status", when);
	for (uint32_t i = 0; i < 11; i++) {
		printf(" %02x", rd(CSIPHY2 + 0x8b0 + 4 * i) & 0xff);
	}
	printf("\n");
	if (smmu_ours) {
		printf("willow: cam: %s: SMMU context %#x address %#x:%#x syndrome %#x; global %#x stream %#x\n", when, rd(smmu_context + 0x58),
		    rd(smmu_context + 0x64), rd(smmu_context + 0x60), rd(smmu_context + 0x68), rd(smmu + 0x048), rd(smmu + 0x054));
	}
}

/* ---- the sensor ---- */

static bool sensor_on;
static uint32_t pins_kept[PINS][2];

static bool
ov_write(uint16_t reg, const uint8_t *bytes, unsigned count)
{
	bool good;

	i2c_start();
	good = i2c_out(OV_ADDRESS << 1) && i2c_out((uint8_t)(reg >> 8)) && i2c_out((uint8_t)reg);
	for (unsigned i = 0; good && i < count; i++) {
		good = i2c_out(bytes[i]);
	}
	i2c_stop();
	return good;
}

static bool
ov_put(uint16_t reg, uint8_t value)
{
	return ov_write(reg, &value, 1) || ov_write(reg, &value, 1);
}

static bool
ov_exposure(uint32_t lines, uint32_t gain, uint32_t frame_lines)
{
	uint8_t exposure[3] = { (uint8_t)(lines >> 12), (uint8_t)(lines >> 4), (uint8_t)(lines << 4) };
	uint8_t analog[2] = { (uint8_t)(gain >> 8), (uint8_t)gain }, length[2] = { (uint8_t)(frame_lines >> 8), (uint8_t)frame_lines };

	return ov_write(0x380e, length, 2) && ov_write(0x3500, exposure, 3) && ov_write(0x3508, analog, 2);
}

static void
sensor_down(void)
{
	const struct camera_socket *s = &sockets[OV_SOCKET];

	if (!sensor_on) {
		return;
	}
	(void)ov_put(0x0100, 0);
	pin_drive(s->reset, false);
	IOSleep(1);
	*pin_cfg(s->mclk_pin) = 0;
	mclk_off(s->mclk);
	pin_drive(123, false);
	for (unsigned i = sizeof(s->enables); i-- > 0;) {
		if (s->enables[i] != 0) {
			pin_drive(s->enables[i], false);
		}
	}
	IOSleep(5);
	for (unsigned i = 0; i < PINS; i++) {
		*pin_io(pins[i].pin) = pins_kept[i][1] & 2;
		*pin_cfg(pins[i].pin) = pins_kept[i][0];
	}
	sensor_on = false;
}

/* The sensor powered and set up, its frames not started. */
static bool
sensor_up(void)
{
	const struct camera_socket *s = &sockets[OV_SOCKET];
	uint8_t id[3] = { 0 };

	if (!cam_socket_answers(OV_SOCKET, true)) {
		return false;
	}
	for (unsigned i = 0; i < PINS; i++) {
		pins_kept[i][0] = *pin_cfg(pins[i].pin);
		pins_kept[i][1] = *pin_io(pins[i].pin);
	}
	sensor_on = true;
	for (unsigned n = 0; n < SOCKETS; n++) {        /* everybody else in reset */
		pin_drive(sockets[n].reset, false);
	}
	(void)redwood_rpm_ldo("the cameras' 1.8 V I/O (pm6125_l12)", 12, 1800000);
	IOSleep(5);
	for (unsigned i = 0; i < sizeof(s->enables) && s->enables[i] != 0; i++) {
		pin_drive(s->enables[i], true);
		IOSleep(1);
	}
	pin_drive(123, cam_select != 0);
	if (!mclk_on(s->mclk)) {
		return false;
	}
	*pin_cfg(s->mclk_pin) = PIN_FUNCTION(s->mclk_function);
	IOSleep(5);
	pin_drive(s->reset, true);
	IOSleep(20);
	sda = s->sda;
	scl = s->scl;
	if (!i2c_at_rest() || !i2c_read(OV_ADDRESS, 0x300a, 2, id, 3) || id[0] != 0x00 || id[1] != 0x88 || id[2] != 0x5a) {
		printf("willow: cam: the OV8856 does not answer (%02x%02x%02x)\n", id[0], id[1], id[2]);
		return false;
	}
	for (uint32_t i = 0; i < mode->count; i++) {
		if (!ov_put(table_regs[mode->first + i].reg, table_regs[mode->first + i].value)) {
			printf("willow: cam: the sensor does not take its register %#x\n", table_regs[mode->first + i].reg);
			return false;
		}
		if (table_regs[mode->first + i].wait != 0) {
			IOSleep(table_regs[mode->first + i].wait);
		}
	}
	return ov_exposure(now.lines, now.gain, now.frame_lines);
}

/* ---- a session: from the first read to 3 s after the last ---- */

static void
exposure_limit(uint32_t *lines, uint32_t *gain, uint32_t *frame_lines)
{
	uint32_t most = OV_FRAME_LINES_MAX;

	*lines = *lines < OV_MARGIN ? OV_MARGIN : *lines > most - OV_MARGIN ? most - OV_MARGIN : *lines;
	*gain = *gain < OV_GAIN_UNITY ? OV_GAIN_UNITY : *gain > OV_GAIN_MAX ? OV_GAIN_MAX : *gain;
	if (*frame_lines < mode->frame_lines) {
		*frame_lines = mode->frame_lines;
	}
	if (*frame_lines < *lines + OV_MARGIN) {
		*frame_lines = *lines + OV_MARGIN;
	}
	*frame_lines = *frame_lines > most ? most : *frame_lines;
}

/* a place for the next frame: the oldest that nobody reads and the VFE does not have (with the lock) */
static int
place_next(void)
{
	int best = -1;

	for (int i = 0; i < PLACES; i++) {
		if ((place[i].state == PLACE_FREE || place[i].state == PLACE_READY) && (best < 0 || place[i].sequence < place[best].sequence)) {
			best = i;
		}
	}
	return best;
}

static void
place_done(int p)
{
	place[p].state = PLACE_READY;
	place[p].sequence = ++frames_done;
	place[p].time = mach_absolute_time();
	place[p].lines = now.lines;
	place[p].gain = now.gain;
	place[p].frame_lines = now.frame_lines;
}

static bool
session_goes_on(void)
{
	return stream_open && stream_ms() - last_read <= IDLE_MS;
}

/* the new exposure, if one was asked for */
static bool
take_exposure(void)
{
	bool changed;

	lck_mtx_lock(&stream_lock);
	changed = ask.pending;
	if (changed) {
		uint32_t lines = ask.lines, gain = ask.gain, frame_lines = ask.frame_lines;

		ask.pending = false;
		exposure_limit(&lines, &gain, &frame_lines);
		now.lines = lines;
		now.gain = gain;
		now.frame_lines = frame_lines;
	}
	lck_mtx_unlock(&stream_lock);
	return changed;
}

static void
chart_line(uint8_t *out, bool odd, uint64_t light)
{
	static const uint16_t bars[8][3] = { { 900, 900, 900 }, { 800, 800, 80 }, { 80, 800, 800 }, { 80, 700, 80 }, { 800, 80, 800 },
		                             { 800, 60, 60 }, { 60, 60, 800 }, { 180, 180, 180 } };

	for (uint32_t x = 0; x < mode->width; x += 4) {
		uint32_t v[4];

		for (uint32_t i = 0; i < 4; i++) {      /* BGGR */
			uint32_t colour = odd ? ((x + i) & 1 ? 0 : 1) : ((x + i) & 1 ? 1 : 2);
			uint64_t shade = 64 + (uint64_t)bars[(x + i) * 8 / mode->width][colour] * light * 2 / 15000;

			v[i] = shade > 1023 ? 1023 : (uint32_t)shade;
			out[x / 4 * 5 + i] = (uint8_t)(v[i] >> 2);
		}
		out[x / 4 * 5 + 4] = (uint8_t)((v[0] & 3) | (v[1] & 3) << 2 | (v[2] & 3) << 4 | (v[3] & 3) << 6);
	}
}

static void
session_chart(void)
{
	while (session_goes_on()) {
		int p;

		(void)take_exposure();
		lck_mtx_lock(&stream_lock);
		p = place_next();
		if (p >= 0) {
			place[p].state = PLACE_WRITING;
		}
		lck_mtx_unlock(&stream_lock);
		if (p >= 0) {
			uint8_t *at = (uint8_t *)(ring + (uint64_t)p * ring_place);
			uint64_t light = (uint64_t)now.lines * now.gain / OV_GAIN_UNITY;

			chart_line(at, false, light);
			chart_line(at + mode_stride(), true, light);
			for (uint32_t y = 2; y < mode->height; y++) {
				memcpy(at + (uint64_t)y * mode_stride(), at + (uint64_t)(y & 1) * mode_stride(), mode_stride());
			}
			lck_mtx_lock(&stream_lock);
			place_done(p);
			lck_mtx_unlock(&stream_lock);
			wakeup(&frames_done);
		}
		IOSleep(90);
	}
}

static bool
tweak_allowed(uint32_t at)
{
	return (at & 3) == 0 && ((at >= CAMSS_PHYS && at < CAMSS_PHYS + CAMSS_SIZE) || (at >= CSIPHY_PHYS && at < CSIPHY_PHYS + CSIPHY_SIZE));
}

static void
tweaks(void)
{
	const char *at = cam_tweak;

	while (*at != 0) {
		unsigned where = 0, value = 0;

		if (sscanf(at, "%x=%x", &where, &value) == 2) {
			if (tweak_allowed(where)) {
				vm_offset_t reg = where >= CAMSS_PHYS ? camss + where - CAMSS_PHYS : csiphy + where - CSIPHY_PHYS;
				uint32_t was = rd(reg);

				wr(reg, value);
				printf("willow: cam: tweak: %#x: %#x -> %#x, reads %#x\n", where, was, value, rd(reg));
			} else {
				printf("willow: cam: tweak: %#x is not the cameras'\n", where);
			}
		}
		while (*at != 0 && *at != ' ') {
			at++;
		}
		while (*at == ' ') {
			at++;
		}
	}
}

static void
session_frames(bool pattern)
{
	int slot[2] = { 0, 1 };                         /* the places the VFE has: ping, pong */
	uint64_t started, said = 0, starts = 0, overflows = 0, seen = 0;
	uint32_t all0 = 0, all1 = 0;

	if (!blocks_up() || !smmu_up() || !vfe_up((uint32_t)RING_ADDRESS, (uint32_t)(RING_ADDRESS + ring_place))) {
		goto out;
	}
	lck_mtx_lock(&stream_lock);
	place[0].state = place[1].state = PLACE_WRITING;
	lck_mtx_unlock(&stream_lock);
	csid_up(pattern);
	(void)ispif_up();
	if (!pattern) {
		csiphy_up();
		if (!sensor_up()) {
			goto out;
		}
	}
	tweaks();
	if (pattern) {
		wr(CSID + 0x0a8, 0xa06437);
	} else if (!ov_put(0x0100, 1)) {
		printf("willow: cam: the sensor does not start\n");
		goto out;
	}
	started = stream_ms();
	while (session_goes_on()) {
		uint32_t status0 = rd(VFE + 0x06c), status1 = rd(VFE + 0x070);

		if (status0 != 0 || status1 != 0) {
			wr(VFE + 0x064, status0);
			wr(VFE + 0x068, status1);
			wr(VFE + 0x058, 1);
			all0 |= status0;
			all1 |= status1;
			starts += status1 >> 29 & 1;
			overflows += status1 >> 9 & 1;
		}
		if (status0 & 1u << 8) {
			int done = !(rd(VFE + 0x338) & 1), next;        /* the one the VFE is not in now */

			lck_mtx_lock(&stream_lock);
			next = place_next();
			if (next >= 0) {
				place[next].state = PLACE_WRITING;
				place_done(slot[done]);
				slot[done] = next;
			} else {
				frames_late++;                  /* (its frame is written over) */
			}
			lck_mtx_unlock(&stream_lock);
			wr(VFE + (done ? VFE_WM0_PONG : VFE_WM0_PING), (uint32_t)(RING_ADDRESS + (uint64_t)slot[done] * ring_place));
			wakeup(&frames_done);
			if (seen++ == 0) {
				printf("willow: cam: THE FIRST FRAME, %llu ms after the start\n", stream_ms() - started);
			}
		}
		if (seen == 0 && stream_ms() - started > 700 && said == 0) {
			said = 1;
			printf("willow: cam: no frame in 700 ms: %llu frame starts, %llu overflows, VFE said %#x %#x so far\n", starts, overflows,
			    all0, all1);
			blocks_say("no frame");
		}
		if (!pattern && take_exposure()) {
			(void)ov_exposure(now.lines, now.gain, now.frame_lines);
		}
		IOSleep(2);
	}
	printf("willow: cam: %llu frames in %llu ms (%llu starts, %llu overflows, %llu late); VFE said %#x %#x\n", seen,
	    stream_ms() - started, starts, overflows, frames_late, all0, all1);
	blocks_say("at the end");
out:
	if (!vfe_down()) {
		stream_broken = true;                   /* the VFE may still write: its power, tables and memory stay */
		sensor_down();
		return;
	}
	if (pattern && blocks_on) {
		wr(CSID + 0x0a8, 0xa06436);
	}
	sensor_down();
	if (blocks_on && !pattern) {
		wr(CSIPHY2 + 0x814, 0);
		wr(CSIPHY2 + 0x818, 0);
	}
	blocks_down();
	smmu_down();
}

static void
session(void)
{
	int source = cam_source;

	mode = &chart_mode;
	if (source == 0) {
		if (!table_load()) {
			return;
		}
		mode = &table_modes[cam_mode_n >= 0 && (unsigned)cam_mode_n < table_mode_count ? (unsigned)cam_mode_n : 0];
	}
	if (!OSCompareAndSwap(0, 1, &cam_busy)) {
		printf("willow: cam: a probe is at the cameras: no pictures now\n");
		return;
	}
	if (cam_setup() && ring_up()) {
		uint32_t lines = mode->frame_lines - OV_MARGIN, gain = 4 * OV_GAIN_UNITY, frame_lines = 0;

		exposure_limit(&lines, &gain, &frame_lines);
		lck_mtx_lock(&stream_lock);
		now.lines = lines;
		now.gain = gain;
		now.frame_lines = frame_lines;
		ask.pending = false;
		frames_done = frames_given = frames_late = 0;
		bzero(place, sizeof(place));
		last_read = stream_ms();
		stream_on = true;
		lck_mtx_unlock(&stream_lock);
		printf("willow: cam: frames of %ux%u from %s\n", mode->width, mode->height, source == 0 ? "the OV8856" : source == 1 ?
		    "the CSID's pattern" : "the chart");
		if (source == 2) {
			session_chart();
		} else {
			session_frames(source == 1);
		}
		lck_mtx_lock(&stream_lock);
		stream_on = false;
		for (int i = 0; i < PLACES; i++) {      /* (a read that is copying finishes first) */
			while (place[i].state == PLACE_READING) {
				(void)msleep(&place[i], &stream_lock, PZERO, "willow-cam-reader", &(struct timespec){ 0, 20 * NSEC_PER_MSEC });
			}
			place[i].state = PLACE_FREE;
		}
		lck_mtx_unlock(&stream_lock);
		if (!stream_broken) {
			ring_down();
		}
		printf("willow: cam: the camera is off: %llu frames made, %llu given\n", frames_done, frames_given);
	}
	OSCompareAndSwap(1, 0, &cam_busy);
}

static void
stream_thread(__unused void *parameter, __unused wait_result_t result)
{
	for (;;) {
		lck_mtx_lock(&stream_lock);
		while (stream_broken || !(stream_open && stream_wanted)) {
			(void)msleep(&stream_open, &stream_lock, PZERO, "willow-cam-idle", NULL);
		}
		stream_wanted = false;
		lck_mtx_unlock(&stream_lock);
		session();
		wakeup(&frames_done);
		IOSleep(200);                           /* (a start that fails is not tried over and over without a breath) */
	}
}

/* ---- /dev/redwood-camera ---- */

static int
stream_dev_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	stream_open = true;
	return stream_broken ? EIO : 0;
}

static int
stream_dev_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	stream_open = false;                            /* (the last close) */
	stream_wanted = false;
	return 0;
}

static int
stream_dev_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct redwood_camera_frame f;
	uint64_t since = stream_ms();
	int b, error;

	lck_mtx_lock(&stream_lock);
	for (;;) {
		last_read = stream_ms();
		if (stream_broken) {
			lck_mtx_unlock(&stream_lock);
			return EIO;
		}
		b = -1;
		for (int i = 0; stream_on && i < PLACES; i++) {
			if (place[i].state == PLACE_READY && place[i].sequence > frames_given && (b < 0 || place[i].sequence > place[b].sequence)) {
				b = i;
			}
		}
		if (b >= 0) {
			break;
		}
		if (stream_ms() - since > 4000) {
			lck_mtx_unlock(&stream_lock);
			return EAGAIN;
		}
		if (!stream_on && !stream_wanted) {
			stream_wanted = true;
			wakeup(&stream_open);
		}
		error = msleep(&frames_done, &stream_lock, PZERO | PCATCH, "willow-cam", &(struct timespec){ 0, 100 * NSEC_PER_MSEC });
		if (error != 0 && error != EWOULDBLOCK) {
			lck_mtx_unlock(&stream_lock);
			return error;
		}
	}
	bzero(&f, sizeof(f));
	memcpy(f.magic, REDWOOD_CAMERA_MAGIC, 8);
	f.header_bytes = sizeof(f);
	f.width = mode->width;
	f.height = mode->height;
	f.stride = mode_stride();
	f.format = 1;
	f.bayer = mode->bayer;
	f.black = 64;
	f.sequence = place[b].sequence;
	f.time = place[b].time;
	f.exposure_lines = place[b].lines;
	f.line_ns = mode->line_ns;
	f.gain = place[b].gain;
	f.gain_unity = OV_GAIN_UNITY;
	f.gain_max = OV_GAIN_MAX;
	f.frame_lines = place[b].frame_lines;
	f.frame_lines_min = mode->frame_lines;
	f.frame_lines_max = OV_FRAME_LINES_MAX;
	f.margin = OV_MARGIN;
	f.sensor = 1;                                   /* iOS's back camera */
	f.focus = REDWOOD_CAMERA_NO_FOCUS;
	if ((size_t)uio_resid(uio) <= sizeof(f)) {      /* only the size is asked for: the frame stays to be read */
		lck_mtx_unlock(&stream_lock);
		return uiomove((caddr_t)&f, (int)MIN(sizeof(f), (size_t)uio_resid(uio)), uio);
	}
	place[b].state = PLACE_READING;
	frames_given = place[b].sequence;
	lck_mtx_unlock(&stream_lock);

	error = uiomove((caddr_t)&f, (int)sizeof(f), uio);
	if (error == 0) {
		vm_offset_t at = ring + (uint64_t)b * ring_place;
		uint32_t n = (uint32_t)MIN((uint64_t)f.stride * f.height, (uint64_t)uio_resid(uio));

		/* (what the VFE wrote went past the processor's caches) */
		for (vm_offset_t part = at; part < at + n; part += 64) {
			__asm__ volatile ("dc civac, %0" : : "r" (part));
		}
		__builtin_arm_dsb(15);
		error = uiomove((caddr_t)at, (int)n, uio);
	}
	lck_mtx_lock(&stream_lock);
	place[b].state = PLACE_READY;
	last_read = stream_ms();
	wakeup(&place[b]);
	lck_mtx_unlock(&stream_lock);
	return error;
}

static int
stream_dev_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct redwood_camera_command c;

	if (uio_resid(uio) < (user_ssize_t)sizeof(c) || uiomove((caddr_t)&c, sizeof(c), uio) != 0) {
		return EINVAL;
	}
	if (c.command == REDWOOD_CAMERA_EXPOSURE) {
		lck_mtx_lock(&stream_lock);
		ask.lines = c.a;
		ask.gain = c.b;
		ask.frame_lines = c.c;
		ask.pending = true;
		lck_mtx_unlock(&stream_lock);
		return 0;
	}
	/* (the front camera is not there yet; there is no lens to move) */
	return c.command == REDWOOD_CAMERA_SENSOR && c.a == 1 ? 0 : EINVAL;
}

static const struct cdevsw stream_cdevsw = {
	.d_open = stream_dev_open, .d_close = stream_dev_close, .d_read = stream_dev_read, .d_write = stream_dev_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cam_source, CTLFLAG_RW | CTLFLAG_LOCKED, &cam_source, 0,
    "/dev/redwood-camera's frames: 0 the sensor's, 1 the CSID's pattern, 2 a chart");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cam_mode, CTLFLAG_RW | CTLFLAG_LOCKED, &cam_mode_n, 0, "which mode of the sensor's table");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cam_select, CTLFLAG_RW | CTLFLAG_LOCKED, &cam_select, 0, "GPIO 123 (cam_sel) while the OV8856 runs");
SYSCTL_STRING(_kern_redwood, OID_AUTO, willow_cam_tweak, CTLFLAG_RW | CTLFLAG_LOCKED, cam_tweak, sizeof(cam_tweak),
    "address=value ...: registers of the camera blocks, written before the frames start");

/* (from redwood_audio.c, beside redwood_camera_init(); boot-arg willow_cam=0: no camera for iOS) */
void
willow_camera_init(void)
{
	char device[16] = "";
	uint32_t wanted = 1, theirs = 0;
	thread_t thread;
	int major;

	(void)PE_parse_boot_argn("willow_cam", &wanted, sizeof(wanted));
	(void)PE_parse_boot_argn("cam", &theirs, sizeof(theirs));
	if (!PE_parse_boot_arg_str("device", device, sizeof(device)) || strcmp(device, "willow") != 0 || wanted == 0 || theirs != 0) {
		return;
	}
	major = cdevsw_add(-1, &stream_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "redwood-camera") == NULL) {
		printf("willow: cam: /dev/redwood-camera cannot be made\n");
		return;
	}
	if (kernel_thread_start(stream_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
		printf("willow: cam: /dev/redwood-camera is there: the OV8856's frames, whenever it is read\n");
	}
}
