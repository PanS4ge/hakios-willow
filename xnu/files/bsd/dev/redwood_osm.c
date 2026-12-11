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
	}
	if (!PE_parse_boot_argn("osm_dump", &dump, sizeof(dump)) || !dump) {
		return;
	}
	if (kernel_thread_start(osm_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
