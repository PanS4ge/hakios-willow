# Wayfinder Map: Willow iOS 16 Bringup

**Label:** `wayfinder:map`  
**Tracker:** local-markdown  
**Status:** In Progress (Active Frontier)

---

## Destination
Boot Apple iOS 16.5 (XNU 8796.121.2 arm64, `iPhone10,3` userland) on Xiaomi Redmi Note 8T (`willow` / Snapdragon 665 SM6125) to a responsive SpringBoard graphical user interface at 60fps with touch input.

---

## Notes
- **Hardware Architecture:** Qualcomm Snapdragon 665 (SM6125 Trinket) with 4x Kryo 260 Gold (Cortex-A73) + 4x Kryo 260 Silver (Cortex-A53) — ARMv8.0-A.
- **Boot Pipeline:** ABL -> `BootShim_willow.bin` -> `SILICIUM_UEFI_willow.fd` -> `loader.efi` -> `mach.development.bcm2837` -> `launchd` -> `SpringBoard`.
- **Standing Boundaries:** Never write or wipe calibration partitions (`persist`, `modemst1`, `modemst2`, `fsg`).
- **Relevant Skills:** `wayfinder`, `swarm`, `research`.

---

## Decisions So Far
- [Fix Early Crash at do_cacheid](tickets/decision_01_pan_in_arm_init.md) — Cortex-A73 lacks ARMv8.1-A FEAT_PAN; patched `msr pan, #1` at `0xfffffff007453e0c` to `nop`.
- [Resolve Menu & Power Reset Inactivity](tickets/decision_02_uefi_reset_and_buttons.md) — Set `.psci_hvc = 1` for hypervisor PSCI reset and prioritize hardware `TCSR_PSHOLD` zeroing.
- [Eliminate Context Switch Panic](tickets/decision_03_machine_switch_context_pan.md) — Replaced all 14 `mrs x8, PAN` reads and neutralized `panic("stack handoff with PAN disabled")` in `_machine_switch_context`.

---

## Active Frontier (Open Decision Tickets)
1. **[TICKET: Thread Bootstrap & Multi-Tasking Bringup](tickets/ticket_04_thread_bootstrap.md)** (`wayfinder:task`)
   - Verify context switch from bootstrap thread to worker threads with neutralized PAN checks.
   - Confirm scheduler timer ticks and CPU affinity across all 8 cores (4 Gold + 4 Silver).
2. **[TICKET: IOKit Device Tree Driver Matching](tickets/ticket_05_iokit_driver_matching.md)** (`wayfinder:research`)
   - Ensure Qualcomm clock controllers (GCC/DISP_CC), Adreno 610 GPU, SPMI, and UFS/eMMC storage nodes bind to Apple IOKit personality drivers.
3. **[TICKET: APFS Root Mount & Userland Exec](tickets/ticket_06_apfs_root_launchd.md)** (`wayfinder:task`)
   - Hand off root APFS container from userdata or ramdisk to `vfs_mountroot()`.
   - Execute `/sbin/launchd` as PID 1.
4. **[TICKET: SpringBoard Framebuffer & SurfaceFlinger/Metal](tickets/ticket_07_springboard_gui.md)** (`wayfinder:prototype`)
   - Map 1080x2340 framebuffer at `0x5C000000`.
   - Render Apple boot logo and transition to SpringBoard composited homescreen.

---

## Not Yet Specified (Fog of War)
- Baseband QMI / modem integration for cellular services.
- Wi-Fi (WCN3990) NVRAM firmware loading under Apple Airport driver stubs.
- Hardware audio codec (WCD9370) routing through Apple CoreAudio daemon.

---

## Out of Scope
- Apple Secure Enclave Processor (SEP) hardware emulation (mocked via software keybag).
- Face ID / Touch ID hardware enrollment.
- Apple Pay / Secure Element transactions.
