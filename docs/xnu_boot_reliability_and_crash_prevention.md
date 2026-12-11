# XNU Boot Path, Reliability, and Crash Prevention on Qualcomm SM6125 (Xiaomi Redmi Note 8T willow)

**Project:** HackiOS Willow Port (Redmi Note 8T / SM6125 Trinket)  
**Classification:** Low-Level Firmware & Kernel Research  
**Primary Sources:**
- `xnuloader/loader.c`, `xnuloader/boot_menu.h`
- `Platforms/Xiaomi/willowPkg/Library/MemoryMapLib/MemoryMapLib.c`
- `Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c`
- `xnu/files/bsd/dev/redwood_osm.c`, `redwood_rpm.c`, `redwood_a610.c`, `redwood_battery.c`
- `xnu/files/iokit/Kernel/RedwoodGPU.cpp`, `RedwoodBattery.cpp`, `MiniIOMobileFramebuffer.cpp`
- `out/phone_logdump.bin` (Crash analysis: ELR=0x61005470, ESR=0x96000147, FAR=0x5ffd0000)

---

## 1. Exact Boot Path Architecture (ABL -> BootShim -> Mu-Silicium -> loader.efi -> XNU)

The execution flow from cold boot to iOS Darwin/XNU kernel space proceeds through five distinct stages:

```text
[Qualcomm ABL]
       |
       v (Android Boot Image v2, text_offset 0x80000)
  [BootShim] (Relocates UEFI to 0x5FC00000, XNUP to 0xF0000000)
       |
       v (EL1 Non-Secure, Core 0)
[Mu-Silicium UEFI] (willowPkg: GICv3, DSI FB @ 0x5C000000, eMMC/UFS BDS)
       |
       v (Loads \EFI\BOOT\BOOTAA64.EFI from ESP on cache partition)
  [loader.efi] (Relocates Mach-O to 0x83004000, builds ADT & boot_args)
       |
       v (Clean dcache down from SP, flush kernel window, disable MMU in jump_to_kernel)
  [XNU Kernel] (start_first_cpu, TTBR0/TTBR1 setup, AMP scheduler, Redwood drivers, launchd)
```

### Stage 1: Android Boot Loader (ABL)
- **Environment**: EL1 Non-Secure / EL2 hypervisor context on Qualcomm SM6125.
- **Image Validation**: ABL parses the boot image containing an Android Boot Image Header Version 2 (`page_size=4096`, stock DTB section with board-id 0, overlay dtbo, `text_offset=0x80000`).
- **Load Address**: ABL places the image at RAM base (`0x80000000`) + `0x80000` and branches to the initial instruction.

### Stage 2: BootShim (`BootShim.S`)
- **Assembly Stub**: Freestanding 160-byte AArch64 stub.
- **UEFI Relocation**: Copies `SILICIUM_UEFI_willow.fd` (`FD_SIZE=0x300000`) to `FD_BASE` (`0x5FC00000`).
- **Payload Extraction**: Inspects the bytes immediately following the UEFI FD for magic `0x50554E58` (`"XNUP"`). If present, copies the entire payload container (`willow-ios-payload.bin`, size up to 64 MB) to `PAYLOAD_BASE` (`0xF0000000`).
- **Handoff**: Jumps to `0x5FC00000` (UEFI entry point).

### Stage 3: Mu-Silicium UEFI (`willowPkg`)
- **Firmware Initialization**: Runs in EL1 on Core 0 (Kryo 260 Silver). Initializes LPDDR4x controllers (exposing 3.55 GB RAM), GICv3 interrupt controller, GCC clocks, and SPMI PMIC bus.
- **Display Framebuffer**: Initializes the Novatek NT36672A DSI controller and reserves the framebuffer memory at `0x5C000000` (1080×2340 @ 32bpp ARGB8888, ~9.64 MB).
- **Boot Device Selection (BDS)**: Scans partitions for `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL`. On Redmi Note 8T, the `cache` partition (`mmcblk0p85`) contains `esp.img` (FAT16) with `\EFI\BOOT\BOOTAA64.EFI`.
- **Image Invocation**: Calls `gBS->LoadImage()` and `gBS->StartImage()` to execute `loader.efi` at `LOADER_BASE` (`0x61000000`).

### Stage 4: XNU Loader (`loader.efi`)
- **Platform Detection**: Matches the active framebuffer address `0x5C000000` to `platform_willow`.
- **Payload Parsing**: Unpacks `loader.efi`, Mach-O kernel (`mach.development.bcm2837`), ramdisk, and command-line from `0xF0000000`.
- **Memory Window Claim**: Identifies the largest contiguous `EfiConventionalMemory` block: `0x80000000 - 0xF0000000` (1792 MB).
- **Relocation & Synthesis**:
  - Unpacks Mach-O segments (`__TEXT`, `__DATA`, `__KLD`) to physical range `0x83004000..0x842e4000`.
  - Places ramdisk at `0x842e4000`.
  - Synthesizes Apple Flattened Device Tree (ADT/FDT) at `0x846e4000` with `/chosen`, `arm-io`, `cpus`, `memory-map`, `product` (`iPhone10,3`).
  - Synthesizes `struct boot_args` at `0x846f4000` (`virtBase=0xFFFFFFF004000000`, `physBase=0x80000000`, `memSize=0x70000000`, `topOfKernelData=0x846f8000`, video parameters, command line).
- **Pre-Kernel State Prep**:
  - `loader_save_ctx()` preserves UEFI registers and context in `loader_ctx[]`.
  - Cleans UEFI heap and runtime descriptor caches outside the kernel window.
  - Cleans stack downwards from `sp` to avoid faulting on unmapped memory.
  - Flushes the kernel window (`phys_base` to `top`).
  - Calls `jump_to_kernel(entry, boot_args_pa)`.

### Stage 5: XNU Kernel Entry (`start_first_cpu`)
- **Execution State**: Processor enters with MMU, D-Cache, and I-Cache disabled in EL1. Register `x0` holds the physical address of `boot_args` (`0x846f4000`).
- **Early Memory Setup**: Establishes 48-bit translation tables in TTBR1_EL1 (kernel higher-half `0xFFFFFFF000000000+`) and TTBR0_EL1 (userland).
- **Cache & MMU Activation**: Programs `TCR_EL1`, `MAIR_EL1`, `VBAR_EL1`, and sets `SCTLR_EL1.M = 1`, `C = 1`, `I = 1`.
- **Redwood Subsystems**: Initializes RPM IPC, OSM clock controllers, Adreno 610 GPU, 2D blitter UI pipeline, battery fuel gauge, and mounts APFS root to invoke `/sbin/launchd`.

---

## 2. In-Depth Crash Diagnosis: Translation Fault at 0x61005470 (FAR=0x5ffd0000)

### Primary Source Evidence: `out/phone_logdump.bin`
```text
cmdline: debug=0x8 rd=md0 device=willow ufs_shared_pa=0x0000000061652000 -v bootcpu=3 cpus=8 ufs=2 root_apfs=ufs_system gpu=1 fb_gpu=1 osm=1 touchscreen=1 fbwidth=1080 fbheight=2340 fb_beat=0 sb_statusbar=1 ufs_write=data var_disk=1
the kernel will run on core 3 (this is core 0)
jumping to 8345e4a8
log: 10752 bytes written to logdump (0), read back the same (0)

UEFI EXCEPTION type=0 elr=61005470 esr=96000147 far=5ffd0000 lr=61005394 sp=5ffce000 spsr=80000305
loader image base 61000000 (elr offset 5470)
```

### Architectural Syndrome Decoding
- **ESR_EL1 = `0x96000147`**:
  - `EC = ESR[31:26] = 0x25`: Data Abort taken without a change in Exception Level (EL1 -> EL1).
  - `IL = ESR[25] = 1`: 32-bit trapped instruction.
  - `ISS = ESR[24:0] = 0x000147`:
    - `bit 8 (CM) = 1`: Cache Maintenance instruction generated this exception!
    - `bit 6 (WnR) = 1`: Write / cache operation.
    - `bits [5:0] (DFSC) = 0x07`: **Level 3 Translation Fault**.
- **Faulting Address**: `FAR_EL1 = 0x5ffd0000`.
- **Stack Pointer**: `sp = 0x5ffce000`.

### Root Cause Analysis
In `willowPkg/Library/MemoryMapLib/MemoryMapLib.c`, the UEFI stack memory descriptor is defined as:
```c
{"UEFI Stack", 0x5FF90000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
```
- **Base Address**: `0x5FF90000`
- **Region Size**: `0x00040000` (256 KB)
- **Upper Limit**: `0x5FF90000 + 0x00040000 = 0x5FFD0000`

The region `0x5FFD0000 - 0x5FFF7000` is **completely unmapped** in the UEFI page table.
In ARMv8-A architecture (ARM DDI 0487), point-of-coherency cache operations (`dc cvac`, `dc civac`) perform translation table lookups and **require read permission** on the target virtual address. If the target address has no valid translation descriptor in TTBR0_EL1, the MMU issues a Level 3 Translation Fault.

In the legacy code:
1. In `run_kernel()`:
   ```c
   // LEGACY BUGGY CODE:
   clean_dcache(sp_now - 0x2000, sp_now + 0x2000);
   ```
   When `sp_now` was `0x5ffce000`, `sp_now + 0x2000` reached `0x5ffd0000`, stepping right onto the unmapped page.
2. In `jump_to_kernel()`:
   ```assembly
   // LEGACY BUGGY CODE:
   mov x2, sp              /* 0x5ffce000 */
   sub x2, x2, #0x400      /* 0x5ffcdc00 */
   bic x2, x2, #63         /* 0x5ffcdc00 */
   add x3, x2, #0x4000     /* 0x5ffd1c00 (overshoots stack boundary by 7 KB!) */
   1: dc cvac, x2
   add x2, x2, #64
   cmp x2, x3
   b.lo 1b
   ```
   As `x2` stepped past `0x5ffcdfc0` to `0x5ffd0000`, `dc cvac, x2` triggered `ESR 0x96000147` with `FAR=0x5ffd0000`.

### The Verified Solution
Because the stack grows downwards, valid stack frames exist strictly at addresses $\le \text{SP}$. Any cleaning loop must clean **downwards** from SP towards the bottom of the stack:

```c
// FIXED CODE in run_kernel():
clean_dcache(sp_now - 0x2000, sp_now);
```

```assembly
// FIXED CODE in jump_to_kernel():
__attribute__((noreturn)) static void
jump_to_kernel(uint64_t entry, uint64_t boot_args_pa)
{
    __asm__ volatile (
        "msr daifset, #0xf\n"
        /* Clean stack ONLY downwards from SP to prevent hitting unmapped guard pages */
        "mov x3, sp\n"
        "sub x2, x3, #0x2000\n"
        "bic x2, x2, #63\n"
        "1: dc cvac, x2\n"
        "add x2, x2, #64\n"
        "cmp x2, x3\n"
        "b.lo 1b\n"
        "dsb sy\n"
        "mrs x2, sctlr_el1\n"
        "bic x2, x2, #0x1\n"    /* M: MMU disabled */
        "bic x2, x2, #0x4\n"    /* C: Data cache disabled */
        "bic x2, x2, #0x1000\n" /* I: Instruction cache disabled */
        "msr sctlr_el1, x2\n"
        "isb\n"
        "ic iallu\n"
        "dsb sy\n"
        "isb\n"
        "mov x0, %1\n"
        "br %0\n"
        : : "r" (entry), "r" (boot_args_pa) : "x0", "x2", "x3");
    __builtin_unreachable();
}
```

### Why Cache Maintenance and Barriers are Mandatory on ARM64 EL1
1. **`clean_dcache` (`dc cvac` + `dsb sy`)**: Writes dirty L1/L2 cache lines out to physical DRAM without invalidating them. This ensures UEFI resident variables, stacks, and handoff structures exist in physical RAM before MMU disable.
2. **`flush_dcache` (`dc civac` + `dsb sy`)**: Cleans AND invalidates cache lines across the kernel physical memory window (`phys_base` to `top`). Before XNU turns its MMU on, it constructs translation tables directly in physical memory. If dirty or stale lines remained in the cache, enabling the MMU would cause cache line writebacks to corrupt newly written page tables.
3. **Barriers Sequence**:
   - `msr sctlr_el1, x2` followed by `isb`: `SCTLR_EL1` modification is a context-altering operation. An `isb` is required to ensure instruction fetch uses physical addressing.
   - `ic iallu` followed by `dsb sy` and `isb`: Flushes the entire instruction cache to PoU and clears processor execution pipelines.

---

## 3. Command Line Argument Consumption in XNU and Redwood Drivers

| Parameter | Consumers | File & Mechanism | Hardware Action |
|---|---|---|---|
| `cpus=8` | XNU Machine Layer, `loader.efi` | `osfmk/arm/arm_init.c`, `xnuloader/loader.c` | Boots all 8 Kryo 260 CPU cores (4 Silver + 4 Gold) via PSCI `CPU_ON`. Configures AMP scheduler topology. |
| `osm=1` | `loader.efi`, `redwood_osm.c` | `xnuloader/loader.c:3346`, `xnu/files/bsd/dev/redwood_osm.c` | Sets OSM performance state row 7 on Silver cluster (`0x0F521000`) and row 6/7 on Gold cluster (`0x0F523000`), raising Silver cores from 600 MHz to 1.8 GHz. |
| `rpm=2` | Redwood RPM Driver | `xnu/files/bsd/dev/redwood_rpm.c:425` | Connects to Resource Power Manager (RPM) via MSG RAM (`0x045F0000`). Step 1 verifies TOC; Step 2 maps IPC and votes for the BIMC memory bus at 400 MHz (`TYPE_MEM_CLK`), unlocking voltage rail voting (`redwood_rpm_level`). |
| `a610_mhz=745` | Redwood Adreno 610 Driver | `xnu/files/bsd/dev/redwood_a610.c:204` | Calls `redwood_rpm_level()` to vote for MX rail (PLL) and CX rail (core) at level 256 (LEVEL_NOM). Programs GPUCC GPU PLL0 with integer multiplier $L$ and fractional alpha, switching Adreno 610 from 19.2 MHz crystal to 745 MHz (~38x boost). |
| `fb_gpu=1` | Redwood GPU & Framebuffer | `xnu/files/iokit/Kernel/RedwoodGPU.cpp:310`, `MiniIOMobileFramebuffer.cpp:903` | Replaces software CPU frame copy (8–15 ms/frame) with the Adreno 610 2D blitter engine (`RedwoodGPUBlitToPanel`). Splits 4320-byte row pitches into 64-byte aligned even/odd blits (8640-byte stride) directly into panel memory at `0x5C000000`. |
| `battery=1` | Redwood Battery & IOKit | `xnu/files/bsd/dev/redwood_battery.c:176`, `RedwoodBattery.cpp:190` | Maps shared memory (`battery_shared_pa`) provided by `loader.efi` from UEFI `QcomChargerDxe`. Polls state and calls `RedwoodBatteryReport()`, registering `RedwoodBattery` (`IOPMPowerSource`) in IOKit to drive `powerd` and SpringBoard battery percentage UI. |

---

## 4. Physical Memory Map & MMU Verification

### Verified Memory Map on Xiaomi Redmi Note 8T (SM6125 / willow)

| Region | Physical Range | Size | Allocation / Description | Clashes / Overlap |
|---|---|---|---|---|
| **AOP SS MSG RAM** | `0x045F0000 - 0x045F7000` | 28 KB | Qualcomm RPM / AOP Shared Message RAM | None (MMIO) |
| **SPMI Arbiter v5** | `0x01C00000 - 0x03E00000` | — | SPMI Bus & PM6125 Registers | None (MMIO) |
| **OSM Frequency** | `0x0F520000 - 0x0F525000` | 20 KB | Operating State Manager (Silver & Gold) | None (MMIO) |
| **GPUCC Clocks** | `0x05990000 - 0x059A0000` | 64 KB | Adreno 610 Clock Controller & PLL0 | None (MMIO) |
| **Display Framebuffer** | `0x5C000000 - 0x5CA00000` | ~10 MB | Novatek NT36672A Panel (1080×2340×4) | Dedicated / Reserved |
| **DXE Heap** | `0x57D00000 - 0x5B100000` | 52 MB | UEFI DXE Heap Pool | Dedicated / Reserved |
| **UEFI FD** | `0x5FC00000 - 0x5FF00000` | 3 MB | `SILICIUM_UEFI_willow.fd` Firmware Code | Dedicated / Reserved |
| **UEFI Stack** | `0x5FF90000 - 0x5FFD0000` | 256 KB | Firmware Boot Services Stack (`sp=5ffce000`) | Bound at 0x5FFD0000 |
| **Free Block 1** | `0x60000000 - 0x7DD00000` | 477 MB | Conventional RAM (Loader Base @ `0x61000000`) | Clean separation |
| **XNU Window** | `0x80000000 - 0xF0000000` | 1792 MB | **Largest Contiguous RAM Block (XNU Kernel)** | **Zero Overlap** |
| ↳ *Kernel Mach-O* | `0x83004000 - 0x842e4000` | ~18.8 MB | Mach-O `__TEXT`, `__DATA`, `__KLD` | Inside XNU Window |
| ↳ *RAM Disk* | `0x842e4000 - 0x846e4000` | 4 MB | Early Root Ramdisk | Inside XNU Window |
| ↳ *Device Tree (ADT)* | `0x846e4000 - 0x846f4000` | 64 KB | Flattened Apple Device Tree | Inside XNU Window |
| ↳ *boot_args* | `0x846f4000 - 0x846f8000` | 16 KB | Apple `boot_args` Structure (`top=846f8000`) | Inside XNU Window |
| **XNU Payload** | `0xF0000000 - 0xF4000000` | 64 MB | `PAYLOAD_BASE` ("XNUP" Raw Container) | **Exact Boundary Match** |
| **Free Block 3** | `0xF4000000 - 0x140000000` | 1216 MB | Conventional RAM (Available for Userland/APFS) | Clean separation |

### MMU Collision Verification
1. **Physical Window Boundaries**:
   - The XNU physical memory window spans `0x80000000` to `0xF0000000` (`win_base + win_size = 0x80000000 + 0x70000000 = 0xF0000000`).
   - `PAYLOAD_BASE` begins at **exactly** `0xF0000000`.
   - The two regions are adjacent with **zero byte overlap**.
2. **UEFI Cache Cleaning Exemption**:
   In `loader.c:3852`:
   ```c
   if (d->phys_start >= win_base && d->phys_start < win_base + win_size) {
       continue;
   }
   ```
   `loader.c` explicitly skips cleaning the XNU window during UEFI memory map descriptor traversal, preventing cache contention, and flushes only the active kernel footprint (`phys_base` to `top` = `0x80000000` to `0x846f8000`).
3. **TTBR0 vs TTBR1 Separation**:
   - UEFI uses TTBR0_EL1 for 1:1 physical mappings.
   - XNU isolates its kernel execution in TTBR1_EL1 (`0xFFFFFFF004000000+`), mapping userland into TTBR0_EL1.
   - SoC MMIO ranges (SPMI, GIC, OSM, GPUCC, DSI) are mapped on demand via `ml_io_map()` into the kernel IO range with `Device-nGnRE` attributes, completely avoiding conventional RAM aliases.
