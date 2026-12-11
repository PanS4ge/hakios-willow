/*
 * The CPU clusters' frequency hardware of the Redmi Note 8T (willow, SM6125): the Gold cluster
 * raised from 300 MHz (osm_gold_thread, below), and read: boot-arg osm_dump=1 with device=willow.
 *
 * Each cluster has an OSM ("operating state manager", dt: qcom,cpucc@f521000, "osm_pwrcl_base"
 * 0xf521000 for Silver, "osm_perfcl_base" 0xf523000 for Gold) that the firmware sets up and Linux
 * only asks for a row of its table (clk-cpu-osm.c). The firmware has Silver's (enable 3, a
 * sequencer, a PLL), not Gold's (enable 2, which then stays at 300 MHz whatever row is asked
 * for). Before anything is written there, this says what is there: once the Gold cores are on
 * (osm_dump_after=S, default 70 s), every word of both blocks that is not zero, side by side, and
 * those of the limits hardware both clusters' "qcom,msm-hw-limits" name (0xf550800, of which
 * Linux's msm_lmh_dcvs.c reads the frequency cap it imposes at +0x704 and the floor at +0x3c0).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include <mach/machine.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_putc(char c);
extern processor_t cpu_to_processor(int cpu);
extern processor_t thread_bind(processor_t processor);
extern wait_result_t thread_block(thread_continue_t continuation);
extern int cpu_number(void);
extern unsigned int real_ncpus;
extern boolean_t ml_set_interrupts_enabled(boolean_t enable);
extern void thread_set_thread_name(thread_t th, const char *name);

static int say(const char *format, ...) __printflike(1, 2);
static bool cpu_governing;                      /* willow: cpu_thread asks for both clusters' rows */
static uint32_t gold_top_row = 6;               /* osm_gold */
static void measure_cores(const char *when);

/* every line to the loader's log as well */
static int
say(const char *format, ...)
{
	char line[400];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	for (const char *c = line; *c != 0; c++) {
		loader_log_putc(*c);
	}
	return printf("%s", line);
}
#define printf say

static inline uint32_t
rd(vm_offset_t address)
{
	return *(volatile uint32_t *)address;
}

#define OSM_PHYS                0x0f520000UL    /* a page below Silver's block, to Gold's end */
#define OSM_SIZE                0x5000UL
#define OSM_SILVER              0x1000          /* 0xf521000 */
#define OSM_GOLD                0x3000          /* 0xf523000 */
#define OSM_BLOCK               0x1400
#define LMH_PHYS                0x0f550000UL
#define LMH_SIZE                0x2000UL
#define LMH_AT                  0x800           /* 0xf550800 */

static void
osm_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint32_t after = 70, lines = 0;
	vm_offset_t osm, lmh;

	PE_parse_boot_argn("osm_dump_after", &after, sizeof(after));
	delay_for_interval(after, NSEC_PER_SEC);
	osm = ml_io_map(OSM_PHYS, OSM_SIZE);
	printf("osm: the clusters' OSM blocks, %u s after the start; offset: Silver (0xf521000) | Gold (0xf523000), "
	    "where either is not zero\n", after);
	for (uint32_t at = 0; at < OSM_BLOCK; at += 16) {
		uint32_t s[4], g[4], any = 0;

		for (int i = 0; i < 4; i++) {
			s[i] = rd(osm + OSM_SILVER + at + 4 * i);
			g[i] = rd(osm + OSM_GOLD + at + 4 * i);
			any |= s[i] | g[i];
		}
		if (any != 0 && lines++ < 320) {
			printf("osm: %#06x: %08x %08x %08x %08x | %08x %08x %08x %08x%s\n", at, s[0], s[1], s[2], s[3], g[0], g[1],
			    g[2], g[3], (s[0] != g[0] || s[1] != g[1] || s[2] != g[2] || s[3] != g[3]) ? "  *" : "");
		}
	}
	printf("osm: %u lines of the blocks not zero\n", lines);
	(void)lmh;
	/*
	 * The clusters' speed, by their own cycle counters (clk-cpu-osm.c, OSM_CYCLE_COUNTER_STATUS_REG 0x9c0:
	 * what Linux gives the scheduler as a core's cycles), read 1 s apart, ten times. The limits
	 * hardware (0xf550800) is not read: the first run's read of it never came back.
	 */
	for (int i = 0; i < 3; i++) {
		uint32_t s0 = rd(osm + OSM_SILVER + 0x9c0), g0 = rd(osm + OSM_GOLD + 0x9c0);
		uint64_t t0 = mach_absolute_time(), ns;

		delay_for_interval(1, NSEC_PER_SEC);
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
		printf("osm: in %llu ms: Silver %u cycles, Gold %u: %llu MHz and %llu MHz; rows asked %u and %u, now %u and %u\n",
		    ns / 1000000, rd(osm + OSM_SILVER + 0x9c0) - s0, rd(osm + OSM_GOLD + 0x9c0) - g0,
		    (uint64_t)(rd(osm + OSM_SILVER + 0x9c0) - s0) * 1000 / ns, (uint64_t)(rd(osm + OSM_GOLD + 0x9c0) - g0) * 1000 / ns,
		    rd(osm + OSM_SILVER + 0x920), rd(osm + OSM_GOLD + 0x920), rd(osm + OSM_SILVER + 0x840), rd(osm + OSM_GOLD + 0x840));
	}
	/*
	 * What OSM's counters say is what it believes it set. What a core does: 64 adds, each needing the
	 * one before, so one a clock on any core (no branch in them: a short loop's branch costs a Gold
	 * core more than a Silver one, which is what the earlier loop of a subtract and a branch measured
	 * as "298 MHz"), 2 million times, timed -- and the core's SCTLR (are its caches on?) and MIDR.
	 * Only the processors there are (real_ncpus): the kernel has 7, the loader keeps core 0, and
	 * binding to an eighth hung the run.
	 */
	measure_cores("as the firmware left them");
	/*
	 * Boot-arg osm_kick=ROW: Gold's cores asked for another row and then for ROW, now that they are on.
	 * The loader asks for its row before the kernel starts the Gold cores, and the firmware sets up
	 * Gold's OSM only when they start (PSCI CPU_ON): if OSM acts on a change of what is asked, and
	 * not on what is asked, it has had none since -- and runs the cluster from its row 0 (GPLL0,
	 * 300 MHz) while its registers say row 6. Linux's governor changes the row all the time.
	 */
	{
		uint32_t kick = 0;

		/* (as Linux: only the first core's register while CORE_DCVS_CTRL, 0xbc, has its bit 0 clear) */
		int cores = (rd(osm + OSM_GOLD + 0xbc) & 1) ? 4 : 1;

		if (PE_parse_boot_argn("osm_kick", &kick, sizeof(kick)) && kick >= 1 && kick <= 7) {
			printf("osm: Gold before the kick: enable %#x, asked %u %u %u %u, 0x840 %u\n", rd(osm + OSM_GOLD),
			    rd(osm + OSM_GOLD + 0x920), rd(osm + OSM_GOLD + 0x924), rd(osm + OSM_GOLD + 0x928), rd(osm + OSM_GOLD + 0x92c),
			    rd(osm + OSM_GOLD + 0x840));
			for (int core = 0; core < cores; core++) {
				*(volatile uint32_t *)(osm + OSM_GOLD + 0x920 + 4 * core) = kick - 1;
			}
			__builtin_arm_dsb(15);
			delay_for_interval(5, NSEC_PER_MSEC);
			for (int core = 0; core < cores; core++) {
				*(volatile uint32_t *)(osm + OSM_GOLD + 0x920 + 4 * core) = kick;
			}
			__builtin_arm_dsb(15);
			delay_for_interval(5, NSEC_PER_MSEC);
			printf("osm: Gold asked for row %u, then %u: asked now %u %u %u %u, 0x840 %u\n", kick - 1, kick,
			    rd(osm + OSM_GOLD + 0x920), rd(osm + OSM_GOLD + 0x924), rd(osm + OSM_GOLD + 0x928), rd(osm + OSM_GOLD + 0x92c),
			    rd(osm + OSM_GOLD + 0x840));
			measure_cores("after the kick");
		}
	}
	thread_bind(PROCESSOR_NULL);
	thread_terminate(current_thread());
}

/*
 * What OSM's counters say is what it believes it set. What a core does: 64 adds, each needing the
 * one before, so one a clock on any core, 2 million times, timed (see osm_thread).
 */
static void
measure_cores(const char *when)
{
	printf("osm: the cores, %s\n", when);
	for (unsigned cpu = 0; cpu < real_ncpus; cpu++) {
		processor_t processor = cpu_to_processor((int)cpu);
		uint64_t x = 0, t0, ns, sctlr, midr, mpidr;

		if (processor == PROCESSOR_NULL) {
			continue;
		}
		thread_bind(processor);
		thread_block(THREAD_CONTINUE_NULL);
		t0 = mach_absolute_time();
		for (int i = 0; i < 2000000; i++) {
			__asm__ volatile (".rept 64\n\tadd %0, %0, #1\n\t.endr" : "+r" (x));
		}
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
		/*
		 * The same with this core's interrupts off: a core that runs at its clock but is kept busy by
		 * interrupts (a timer that fires for ever, say) is slow above and fast here; a core whose
		 * clock is slow is slow in both. (The time base, CNTVCT, goes on without interrupts.)
		 */
		/*
		 * ... and counted by the core's own PMU meanwhile: its cycle counter runs at the core's clock,
		 * whatever OSM believes (a core at 1.8 GHz that waits on something is many cycles an add; a core
		 * at 300 MHz is one), with the instructions it finished and how often its instruction cache and
		 * instruction TLB had to fetch (a core that runs its loop out of memory, not its cache, misses
		 * on every line). The PMU is left as it was found.
		 */
		{
			boolean_t was = ml_set_interrupts_enabled(FALSE);
			uint64_t t1, ns_off, pmcr, enabled, filter, types[3], c0, c1, e0[3], e1[3];

			pmcr = __builtin_arm_rsr64("PMCR_EL0");
			enabled = __builtin_arm_rsr64("PMCNTENSET_EL0");
			filter = __builtin_arm_rsr64("PMCCFILTR_EL0");
			types[0] = __builtin_arm_rsr64("PMEVTYPER0_EL0");
			types[1] = __builtin_arm_rsr64("PMEVTYPER1_EL0");
			types[2] = __builtin_arm_rsr64("PMEVTYPER2_EL0");
			__builtin_arm_wsr64("PMCCFILTR_EL0", 0);                /* EL1 and EL0 */
			__builtin_arm_wsr64("PMEVTYPER0_EL0", 0x01);            /* L1I_CACHE_REFILL */
			__builtin_arm_wsr64("PMEVTYPER1_EL0", 0x08);            /* INST_RETIRED */
			__builtin_arm_wsr64("PMEVTYPER2_EL0", 0x02);            /* L1I_TLB_REFILL */
			__builtin_arm_wsr64("PMCR_EL0", (pmcr & ~0x8ull) | 0x41);       /* E, a 64-bit cycle counter, not divided by 64 */
			__builtin_arm_wsr64("PMCNTENSET_EL0", 0x80000007ull);
			__builtin_arm_isb(15);
			t1 = mach_absolute_time();
			c0 = __builtin_arm_rsr64("PMCCNTR_EL0");
			e0[0] = __builtin_arm_rsr64("PMEVCNTR0_EL0");
			e0[1] = __builtin_arm_rsr64("PMEVCNTR1_EL0");
			e0[2] = __builtin_arm_rsr64("PMEVCNTR2_EL0");
			for (int i = 0; i < 2000000; i++) {
				__asm__ volatile (".rept 64\n\tadd %0, %0, #1\n\t.endr" : "+r" (x));
			}
			c1 = __builtin_arm_rsr64("PMCCNTR_EL0");
			e1[0] = __builtin_arm_rsr64("PMEVCNTR0_EL0");
			e1[1] = __builtin_arm_rsr64("PMEVCNTR1_EL0");
			e1[2] = __builtin_arm_rsr64("PMEVCNTR2_EL0");
			absolutetime_to_nanoseconds(mach_absolute_time() - t1, &ns_off);
			__builtin_arm_wsr64("PMCNTENCLR_EL0", ~enabled & 0x80000007ull);
			__builtin_arm_wsr64("PMEVTYPER0_EL0", types[0]);
			__builtin_arm_wsr64("PMEVTYPER1_EL0", types[1]);
			__builtin_arm_wsr64("PMEVTYPER2_EL0", types[2]);
			__builtin_arm_wsr64("PMCCFILTR_EL0", filter);
			__builtin_arm_wsr64("PMCR_EL0", pmcr);
			__builtin_arm_isb(15);
			ml_set_interrupts_enabled(was);
			printf("osm: cpu %u: with its interrupts off: %llu MHz by the adds; ITS PMU: %llu cycles in %llu us = %llu MHz, "
			    "%llu instructions (%llu.%02llu a cycle), %llu instruction cache refills, %llu instruction TLB refills\n",
			    cpu, ns_off ? 128000000000ull / ns_off : 0, c1 - c0, ns_off / 1000, ns_off ? (c1 - c0) * 1000 / ns_off : 0,
			    (uint64_t)(uint32_t)(e1[1] - e0[1]), c1 > c0 ? (uint64_t)(uint32_t)(e1[1] - e0[1]) / (c1 - c0) : 0,
			    c1 > c0 ? (uint64_t)(uint32_t)(e1[1] - e0[1]) * 100 / (c1 - c0) % 100 : 0,
			    (uint64_t)(uint32_t)(e1[0] - e0[0]), (uint64_t)(uint32_t)(e1[2] - e0[2]));
		}
		sctlr = __builtin_arm_rsr64("SCTLR_EL1");
		midr = __builtin_arm_rsr64("MIDR_EL1");
		mpidr = __builtin_arm_rsr64("MPIDR_EL1");
		printf("osm: cpu %u (on cpu %d, MPIDR %#llx, MIDR %#llx): 128M dependent adds in %llu us: %llu MHz; "
		    "SCTLR %#llx (caches %s, instruction cache %s)\n", cpu, cpu_number(), mpidr & 0xffffff, midr,
		    ns / 1000, ns ? 128000000000ull / ns : 0, sctlr, (sctlr & 4) ? "on" : "OFF", (sctlr & 0x1000) ? "on" : "OFF");
	}
}

/*
 * The Gold cluster at its speed (boot-arg osm_gold=ROW, default 6: 1804 MHz; 7: 2016; 0: left alone).
 * The firmware sets up Gold's OSM when the cluster's first core starts (PSCI CPU_ON) and leaves it
 * on its row 0 -- GPLL0, 300 MHz, which is what every Gold core ran at until run 70. A row asked
 * for before that (the loader's osm=1) is never acted on; one asked for after, as Linux's
 * clk-cpu-osm asks (DCVS_PERF_STATE_DESIRED_REG(0) only, CORE_DCVS_CTRL bit 0 being clear), is:
 * the cores' own cycle counters then count 1804 MHz. So: once this thread has run on every core
 * (all of them are on), the row below and then the row; and every 10 s, if the firmware has put
 * the register back (a cluster that went down and up again), the same once more.
 */
static void
osm_gold_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t row = (uint32_t)(uintptr_t)parameter, gold = 0, cores, again = 0;
	vm_offset_t osm;

	for (unsigned cpu = 0; cpu < real_ncpus; cpu++) {
		processor_t processor = cpu_to_processor((int)cpu);

		if (processor == PROCESSOR_NULL) {
			continue;
		}
		thread_bind(processor);
		thread_block(THREAD_CONTINUE_NULL);
		gold += ((__builtin_arm_rsr64("MPIDR_EL1") >> 8) & 0xff) == 1;
	}
	thread_bind(PROCESSOR_NULL);
	thread_block(THREAD_CONTINUE_NULL);
	osm = ml_io_map(OSM_PHYS, OSM_SIZE);
	cores = (rd(osm + OSM_GOLD + 0xbc) & 1) ? 4 : 1;
	for (;;) {
		if (cpu_governing) {
			delay_for_interval(10, NSEC_PER_SEC);   /* (cpu_thread, below, asks for Gold's rows now) */
			continue;
		}
		if (rd(osm + OSM_GOLD + 0x920) != row) {
			uint32_t was = rd(osm + OSM_GOLD + 0x920);

			for (uint32_t core = 0; core < cores; core++) {
				*(volatile uint32_t *)(osm + OSM_GOLD + 0x920 + 4 * core) = row - 1;
			}
			__builtin_arm_dsb(15);
			delay_for_interval(2, NSEC_PER_MSEC);
			for (uint32_t core = 0; core < cores; core++) {
				*(volatile uint32_t *)(osm + OSM_GOLD + 0x920 + 4 * core) = row;
			}
			__builtin_arm_dsb(15);
			if (again++ < 8) {
				printf("osm: the Gold cluster (%u of its cores seen running) asked for row %u, %u MHz (it asked for %u; "
				    "OSM enable %#x, now at %u)\n", gold, row, (rd(osm + OSM_GOLD + 0x110 + 0x20 * row) & 0xff) * 192 / 10, was,
				    rd(osm + OSM_GOLD), rd(osm + OSM_GOLD + 0x840));
			}
		}
		delay_for_interval(10, NSEC_PER_SEC);
	}
}

/*
 * willow: the cores' speed by what there is to do (2026-12-11). Until now the loader put Silver on
 * its top row and osm_gold_thread put Gold on osm_gold, for the whole run: full clock and voltage
 * also while the phone lay locked. Now, 90 s after the start (the boot and iOS's first minutes at
 * full speed), this thread looks at how busy the busiest core was -- processor_cpu_load_info(),
 * every 100 ms with the screen on, every 500 ms with it off -- and asks both clusters' OSM for a row:
 *   - 60 % busy or more: the cap at once; 30 % or less: a row lower, with the screen on only after
 *     three such looks in a row (300 ms: an animation's quiet frames do not slow it); else as it is;
 *   - the cap: on a charger with the screen on, the top (as before); on battery with the screen
 *     on, the highest row up to kern.redwood.willow_cpu_battery_mhz (1420); with the screen off,
 *     up to kern.redwood.willow_cpu_dark_mhz (1018);
 *   - the floor: Silver's row 1 with the screen on (a touch finds the cores awake enough), 0 off;
 *   - Gold: its highest row not faster than Silver's, at least row 1 (row 0 is its 300 MHz GPLL0
 *     source, which it may not leave again); its top (osm_gold) when Silver is at its top on a charger.
 * The OSM sets each row's voltage itself (the table's second word), as for Linux's clk-cpu-osm.
 * kern.redwood.willow_cpu: 0 this (default); 1 the top always (as before); 2 the battery cap always.
 * Read: willow_cpu_mhz, willow_cpu_gold_mhz, willow_cpu_busy (%), willow_cpu_changes.
 */
extern int willow_display_is_dark(void);       /* redwood_battery.c */
extern int willow_on_charger(void);            /* redwood_battery.c */
extern void processor_cpu_load_info(processor_t processor, natural_t ticks[CPU_STATE_MAX]);

SYSCTL_DECL(_kern_redwood);

#define CPU_CORES_SEEN          8
#define CPU_ROWS                8

static int cpu_mode, cpu_battery_mhz = 1420, cpu_dark_mhz = 1018;
static int cpu_silver_mhz, cpu_gold_mhz, cpu_busy = -1;
static uint64_t cpu_changes;

SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cpu, CTLFLAG_RW | CTLFLAG_LOCKED, &cpu_mode, 0,
    "the cores' speed: 0 by load, screen and charger; 1 the top always; 2 the battery cap always");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cpu_battery_mhz, CTLFLAG_RW | CTLFLAG_LOCKED, &cpu_battery_mhz, 0,
    "the cores' cap on battery with the screen on, MHz");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cpu_dark_mhz, CTLFLAG_RW | CTLFLAG_LOCKED, &cpu_dark_mhz, 0,
    "the cores' cap with the screen off, MHz");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cpu_mhz, CTLFLAG_RD | CTLFLAG_LOCKED, &cpu_silver_mhz, 0,
    "the Silver cluster's row now, MHz (0 before the thread starts)");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cpu_gold_mhz, CTLFLAG_RD | CTLFLAG_LOCKED, &cpu_gold_mhz, 0,
    "the Gold cluster's row now, MHz");
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_cpu_busy, CTLFLAG_RD | CTLFLAG_LOCKED, &cpu_busy, 0,
    "how busy the busiest core was in the last look, percent");
SYSCTL_QUAD(_kern_redwood, OID_AUTO, willow_cpu_changes, CTLFLAG_RD | CTLFLAG_LOCKED, &cpu_changes,
    "how often the rows were changed");

/* a cluster's rows while their frequencies rise (a table ends where they stop), in MHz */
static uint32_t
cpu_table(vm_offset_t osm, uint32_t block, uint32_t *mhz)
{
	uint32_t rows = 0;

	for (uint32_t r = 0; r < CPU_ROWS; r++) {
		uint32_t f = (rd(osm + block + 0x110 + 0x20 * r) & 0xff) * 192 / 10;

		if (f == 0 || (r > 0 && f <= mhz[r - 1])) {
			break;
		}
		mhz[r] = f;
		rows = r + 1;
	}
	return rows;
}

/* the highest row not above `limit' MHz (row 0 when none is) */
static uint32_t
cpu_row_for(const uint32_t *mhz, uint32_t rows, uint32_t limit)
{
	uint32_t row = 0;

	for (uint32_t r = 0; r < rows; r++) {
		if (mhz[r] <= limit) {
			row = r;
		}
	}
	return row;
}

static void
cpu_thread(__unused void *parameter, __unused wait_result_t result)
{
	static natural_t last[CPU_CORES_SEEN][CPU_STATE_MAX];
	uint32_t silver[CPU_ROWS] = { 0 }, gold[CPU_ROWS] = { 0 }, silver_rows, gold_rows, gold_cores, row, gold_row;
	unsigned said = 0, calm = 0;
	vm_offset_t osm;

	delay_for_interval(90, NSEC_PER_SEC);
	osm = ml_io_map(OSM_PHYS, OSM_SIZE);
	silver_rows = cpu_table(osm, OSM_SILVER, silver);
	gold_rows = cpu_table(osm, OSM_GOLD, gold);
	if (silver_rows < 2 || gold_rows < 2 || gold_top_row >= gold_rows) {
		printf("willow: cpu: the OSM tables look wrong (Silver %u rows, Gold %u): left at full speed\n", silver_rows, gold_rows);
		thread_terminate(current_thread());
		return;
	}
	printf("willow: cpu: Silver %u/%u/%u/%u/%u/%u/%u/%u MHz, Gold %u/%u/%u/%u/%u/%u/%u/%u MHz: by load from now on "
	    "(battery cap %d MHz, screen off %d MHz)\n", silver[0], silver[1], silver[2], silver[3], silver[4], silver[5], silver[6],
	    silver[7], gold[0], gold[1], gold[2], gold[3], gold[4], gold[5], gold[6], gold[7], cpu_battery_mhz, cpu_dark_mhz);
	gold_cores = (rd(osm + OSM_GOLD + 0xbc) & 1) ? 4 : 1;
	row = rd(osm + OSM_SILVER + 0x920);
	row = row < silver_rows ? row : silver_rows - 1;
	gold_row = rd(osm + OSM_GOLD + 0x920);
	cpu_governing = true;
	for (;;) {
		bool dark = willow_display_is_dark() != 0, charger = willow_on_charger() != 0;
		int mode = cpu_mode;
		uint32_t busy = 0, cap, floor, want, gold_want;
		bool top = mode == 1 || (mode != 2 && charger && !dark);

		for (unsigned cpu = 0; cpu < real_ncpus && cpu < CPU_CORES_SEEN; cpu++) {
			processor_t processor = cpu_to_processor((int)cpu);
			natural_t ticks[CPU_STATE_MAX] = { 0 };
			uint32_t work, idle;

			if (processor == PROCESSOR_NULL) {
				continue;
			}
			processor_cpu_load_info(processor, ticks);
			work = (ticks[CPU_STATE_USER] - last[cpu][CPU_STATE_USER]) + (ticks[CPU_STATE_SYSTEM] - last[cpu][CPU_STATE_SYSTEM]);
			idle = ticks[CPU_STATE_IDLE] - last[cpu][CPU_STATE_IDLE];
			memcpy(last[cpu], ticks, sizeof(ticks));
			if (work + idle > 0 && work * 100 / (work + idle) > busy) {
				busy = work * 100 / (work + idle);
			}
		}
		cpu_busy = (int)busy;
		if (top) {
			cap = silver_rows - 1;
		} else if (dark && mode != 2) {
			cap = cpu_row_for(silver, silver_rows, cpu_dark_mhz > 0 ? (uint32_t)cpu_dark_mhz : 0);
		} else {
			cap = cpu_row_for(silver, silver_rows, cpu_battery_mhz > 0 ? (uint32_t)cpu_battery_mhz : 0);
		}
		floor = dark ? 0 : 1;
		floor = floor < cap ? floor : cap;
		want = row;
		if (mode == 1 || busy >= 60) {
			want = cap;
			calm = 0;
		} else if (busy <= 30 && row > floor) {
			if (++calm >= (dark ? 1U : 3U)) {
				want = row - 1;
				calm = 0;
			}
		} else {
			calm = 0;
		}
		want = want > cap ? cap : want < floor ? floor : want;
		gold_want = top && want == silver_rows - 1 ? gold_top_row : cpu_row_for(gold, gold_rows, silver[want]);
		gold_want = gold_want < 1 ? 1 : gold_want > gold_top_row ? gold_top_row : gold_want;

		if (want != row || rd(osm + OSM_SILVER + 0x920) != want) {
			for (uint32_t core = 0; core < 4; core++) {
				*(volatile uint32_t *)(osm + OSM_SILVER + 0x920 + 4 * core) = want;
			}
			__builtin_arm_dsb(15);
		}
		if (gold_want != gold_row || rd(osm + OSM_GOLD + 0x920) != gold_want) {
			if (gold_want > gold_row) {
				/* up: the row below first, then the row, as osm_gold_thread raises it */
				for (uint32_t core = 0; core < gold_cores; core++) {
					*(volatile uint32_t *)(osm + OSM_GOLD + 0x920 + 4 * core) = gold_want - 1;
				}
				__builtin_arm_dsb(15);
				delay_for_interval(2, NSEC_PER_MSEC);
			}
			for (uint32_t core = 0; core < gold_cores; core++) {
				*(volatile uint32_t *)(osm + OSM_GOLD + 0x920 + 4 * core) = gold_want;
			}
			__builtin_arm_dsb(15);
		}
		if (want != row || gold_want != gold_row) {
			cpu_changes++;
			if (said++ < 16) {
				printf("willow: cpu: busy %u%%, screen %s, %s: Silver %u MHz, Gold %u MHz\n", busy, dark ? "off" : "on",
				    charger ? "charger" : "battery", silver[want], gold[gold_want]);
			}
		}
		row = want;
		gold_row = gold_want;
		cpu_silver_mhz = (int)silver[row];
		cpu_gold_mhz = (int)gold[gold_row];
		delay_for_interval(dark ? 500 : 100, NSEC_PER_MSEC);
	}
}

void
redwood_osm_init(void)
{
	uint32_t dump = 0, row = 6;
	char device[16] = "";
	thread_t thread;

	if (!PE_parse_boot_arg_str("device", device, sizeof(device)) || strcmp(device, "willow") != 0) {
		return;
	}
	PE_parse_boot_argn("osm_gold", &row, sizeof(row));
	if (row >= 1 && row <= 7 && kernel_thread_start(osm_gold_thread, (void *)(uintptr_t)row, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "osm: the Gold cluster's speed");
		thread_deallocate(thread);
		gold_top_row = row;
		/* willow: and the speed by load (cpu_thread), once Gold is up */
		if (kernel_thread_start(cpu_thread, NULL, &thread) == KERN_SUCCESS) {
			thread_set_thread_name(thread, "willow: the cores' speed");
			thread_deallocate(thread);
		}
	}
	if (!PE_parse_boot_argn("osm_dump", &dump, sizeof(dump)) || !dump) {
		return;
	}
	if (kernel_thread_start(osm_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
