# Research Note: Run 28 `unexpected SIGKILL of init` (`namespace 9 code 0x1`) & Payload/Ramdisk Analysis

## Executive Summary

Run 28 crashed immediately during PID 1 launch because:

1. **Stale on-device `boot` payload**: According to `@boot-investigator` (#83) and `@verifier-host` (#84), the device UFS `boot` partition (`mmcblk0p72`) still contained the older Run 23/24 boot image (`loader.efi=0x14800`, `cmdline=0x111`, no `resident` entry, APFS ramdisk `91bde04e3c41b2c7...` with `40 files, 21 directories, 66 blocks of 4096 used`), matching [run28_extracted_logs.txt](file:///C:/Users/patry/Desktop/redmi7aios/out/run28_extracted_logs.txt).
2. **Dynamic `/sbin/launchd` without `/usr/lib/dyld`**: In that 4 MB APFS ramdisk, `/sbin/launchd` (and `init`, `launchd.darwin`, `launchd.ios`) matches [extracted_ramdisk_launchd.bin](file:///C:/Users/patry/Desktop/redmi7aios/extracted_ramdisk_launchd.bin) (`70,224` bytes, `sha256` prefix `4e16f553cb819665`, Mach-O with `LC_MAIN`, `LC_LOAD_DYLINKER /usr/lib/dyld`, and `LC_CODE_SIGNATURE`), while `/usr/lib/dyld` does not exist in the ramdisk.
3. **Exact kernel panic path**: `_load_dylinker` fails `_namei("/usr/lib/dyld")` with `ENOENT` (`2`) and returns `8` (`LOAD_NODYLD`). `_exec_mach_imgact` treats every non-zero `_load_machfile` return value other than `11` as fatal, calls `os_reason_create(9, 1)` (`OS_REASON_EXEC`, code `0x1`), and sends `SIGKILL` (`9`) to `initproc`, causing `_psignal_internal` at `0xfffffff0077e1f7c` to panic with:
   `panic(cpu 6 caller 0xfffffff0077e1f7c): unexpected SIGKILL of init  with reason -- namespace 9 code 0x1 description none`.
4. **Why `exectrace` diagnostics were absent**: According to `#83`/`#84`, `esp.img` on UFS `cache` (`mmcblk0p82`) still held `0x14800` `BOOTAA64.EFI`, which supplied the Run 28 Choice 1 `Boot args` string (`0x111` bytes, lacking `systrace=1` and `applog=1`). With `exec_trace` (`systrace` tunable at `0xfffffff0071e8e00`) equal to `0`, `_exec_mach_imgact` skipped printing `exectrace: %s: load_machfile failed: %d`.

Two secondary traps were also confirmed in local tooling and images:
- Stripping `LC_LOAD_DYLINKER` while retaining `LC_MAIN` (as done in `70,208`-byte diagnostic binaries and [build_diagnostic_run.py](file:///C:/Users/patry/Desktop/willow-hackios-userland/build_diagnostic_run.py)) **still triggers the exact same `namespace 9 code 0x1` panic** (`LOAD_BADMACHO = 4`).
- Current local [root.apfs](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/root.apfs) (embedded in the newer [willow-ios-trinket.img](file:///C:/Users/patry/Desktop/willow-hackios/out/willow-ios-trinket.img)) and [new_ramdisk.apfs](file:///C:/Users/patry/Desktop/willow-hackios/out/new_ramdisk.apfs) store `/sbin/launchd` with Windows-inherited POSIX mode `100666` (`-rw-rw-rw-`). Because [apfs_vfsops.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/miscfs/apfs/apfs_vfsops.c#L1168) does not mark the mount `vfs_setauthopaque`, flashing those images as-is will fail earlier in `exec_check_permissions` with `EACCES` (`errno 13`).

---

## 1. Run 28 Log & Backtrace Resolution

Observed in [run28_extracted_logs.txt](file:///C:/Users/patry/Desktop/redmi7aios/out/run28_extracted_logs.txt):

```text
payload entry 'loader.efi' size 14800
payload entry 'kernel' size ee6390
payload entry 'ramdisk' size 400000
payload entry 'cmdline' size 111
[   24.322755]: apfs: volume 0 "redwood" of container 0 (at 0 MB): 40 files, 21 directories, 66 blocks of 4096 used
[   24.340519]: bsd_init: bsd_do_post - doneload_init_program: attempting to load /usr/appleinternal/sbin/launchd.development
[   24.352497]: load_init_program: attempting to load /sbin/launchd
panic(cpu 6 caller 0xfffffff0077e1f7c): unexpected SIGKILL of init  with reason -- namespace 9 code 0x1 description none
```

Boot args recorded in Run 28 (`cmdline` size `0x111`):

```text
debug=0x8 bootcpu=1 core=1 rd=md0 device=willow ufs_shared_pa=0x000000006102a000 battery_shared_pa=0x0000000061016000 -v bootcpu=1 core=1 cpus=8 osm=1 rpm=2 a610_mhz=745 gpu=1 fb_gpu=1 glasync=1 battery=1 ufs=2 root_apfs=ufs_system ufs_write=data var_disk=1 touchscreen=1 fbwidth=1080 fbheight=2340 fb_beat=0 sb_statusbar=1 cs_enforcement_disable=1 amfi_get_out_of_my_way=1 unentitled_ios_sim_launch=1 amfi_allow_any_signature=1 cs_allow_invalid=1 cs_debug=1 small_cores_after=0
```

Backtrace frames resolved against [mach.development.bcm2837](file:///C:/Users/patry/Desktop/willow-hackios/prebuilt/mach.development.bcm2837) (`llvm-objdump.exe`):

| Frame Address | Symbol + Offset | Function Base | Call Instruction / Role |
| :--- | :--- | :--- | :--- |
| `0xfffffff007acce50` | `_Assert` | — | Panic assertion / abort frame |
| `0xfffffff0077e1f7c` | `_psignal_internal+0x9a8` | `0xfffffff0077e15d4` | `0xfffffff0077e1f78: bl _panic` (initproc SIGKILL panic) |
| `0xfffffff0077bddac` | `_exec_mach_imgact+0xc04` | `0xfffffff0077bd1a8` | `0xfffffff0077bdda8: bl _psignal_with_reason` |
| `0xfffffff0077c103c` | `_exec_activate_image+0x470` | `0xfffffff0077c0bcc` | `0xfffffff0077c1038: bl _exec_mach_imgact` |
| `0xfffffff0077c226c` | `___mac_execve+0x168` | — | Execve syscall handler |
| `0xfffffff0077c28b0` | `_load_init_program_at_path+0x118` | — | Init exec invocation |
| `0xfffffff0077c26e4` | `_load_init_program+0x180` | `0xfffffff0077c2564` | Falls back from `/usr/appleinternal/sbin/launchd.development` (`ENOENT=2`) to `/sbin/launchd` |
| `0xfffffff007795cd0` | `_bsdinit_task+0x74` | `0xfffffff007795c5c` | `0xfffffff007795ccc: bl _load_init_program` |
| `0xfffffff0077e2fe4` | `_bsd_ast+0x330` | `0xfffffff0077e2cb4` | `0xfffffff0077e2fe0: bl _bsdinit_task` |

*(Note: per `#84`, `run29_logdump_raw.bin` shares the exact same first 16 MB as Run 28 and the on-device `logdump` partition.)*

---

## 2. XNU Disassembly Verification (`mach.development.bcm2837`)

### 2.1 `exec_check_permissions` (`_exec_activate_image`)

Inside `_exec_activate_image` (`0xfffffff0077c0bcc`), permission checks run **before** `0xfffffff0077c1038: bl _exec_mach_imgact`:
- `0xfffffff0077c0f10: bl _vnode_mount`
- `0xfffffff0077c0f14: bl _vfs_authopaque`
- `0xfffffff0077c0f1c..28`: `ldrh w8, [x25, #0x4c]; mov w9, #0x49; tst w8, w9; b.eq 0x77c0f70` (`w22 = 13`, `EACCES`).

In [apfs_vfsops.c](file:///C:/Users/patry/Desktop/willow-hackios/xnu/files/bsd/miscfs/apfs/apfs_vfsops.c#L1168), the APFS mount calls `vfs_setflags(mp, MNT_RDONLY | MNT_LOCAL);` and never calls `vfs_setauthopaque`. Therefore, XNU checks POSIX execute bits (`va_mode & 0x49`). Run 28 passed this check (its ramdisk `/sbin/launchd` was executable) and reached `_exec_mach_imgact`.

### 2.2 `_exec_mach_imgact` -> `os_reason_create(9, 1)` -> `_psignal_internal`

In `_exec_mach_imgact` (`0xfffffff0077bd1a8`), verified alongside [redwood.patch](file:///C:/Users/patry/Desktop/willow-hackios/xnu/redwood.patch#L540-L625):
- `0xfffffff0077bd448: bl _load_machfile`
- `0xfffffff0077bd450: cbz w0, 0x77bd47c`
- If `exec_trace` (`systrace` tunable at `0xfffffff0071e8e00`) is non-zero, `0xfffffff0077bd470` logs `exectrace: %s: load_machfile failed: %d`. Because Run 28 boot args lacked `systrace=1`, this tracepoint was not printed.
- `0xfffffff0077bd484: bl _load_return_to_errno`
- `0xfffffff0077bd4a0..a4: cmp w24, #0xb; b.ne 0x77bdd34` — **any** non-zero `_load_machfile` return code `lret != 11` branches to `0xfffffff0077bdd34`:
  - `0xfffffff0077bdd34..3c: mov w0, #0x9; mov w1, #0x1; bl _os_reason_create` (`namespace = 9` / `OS_REASON_EXEC`, `code = 0x1`)
  - `0xfffffff0077bdd78: tbnz w25, #0x4, ...`
  - `0xfffffff0077bdd9c..a8: bl _current_proc; mov w1, #0x9; mov x2, x22; bl _psignal_with_reason` (`SIGKILL = 9`).

In `_psignal_internal` (`0xfffffff0077e15d4`):
- `0xfffffff0077e162c..3c`: `cmp w22, #0x9; b.ne ...; ldr x8, [x8, #0x170]` (`initproc`); `cmp x8, x24; b.eq 0x77e1ebc` -> `0xfffffff0077e1f08` -> `0xfffffff0077e1f78: bl _panic` with `"unexpected SIGKILL of %s %s with reason -- namespace %d code 0x%llx description %.800s"` (`"init"`).

### 2.3 `_load_machfile`, `_parse_machfile`, `_load_dylinker`, `_load_main`

`_load_return_to_errno` (`0xfffffff0077c31cc`) maps Mach-O loader codes via table `0xfffffff007041738` (indices `1..12`, default `0x55` = `85`):
- `1 -> 86`, `2 -> 88`, `3 -> 87`, `4 -> 85` (`LOAD_BADMACHO`), `5 -> 12`, `6 -> 13`, `7 -> 12`, `8 -> 2` (`LOAD_NODYLD` -> `ENOENT`), `9 -> 5`, `10 -> 80`, `11 -> 88`, `12 -> 0`.

Two distinct `_parse_machfile` (`0xfffffff0078575dc`) failure modes both cause `_load_machfile` to return a code `!= 0 && != 11` and therefore both trigger the identical `namespace 9 code 0x1` panic:

1. **Dynamic Mach-O with missing `/usr/lib/dyld` (Run 23 / Run 24 Boot 1 / Run 28)**:
   - `_parse_machfile` calls `_load_dylinker` (`0xfffffff00785ae5c`) at `0xfffffff0078584fc`.
   - `_load_dylinker` calls `_namei("/usr/lib/dyld")` at `0xfffffff00785b004`.
   - On `ENOENT` (`0xfffffff00785b00c: cmp w0, #0x2`), `0xfffffff00785b014: mov w19, #0x8` returns **`8` (`LOAD_NODYLD`)**. (If `/usr/lib/dyld` exists but fails `vnode_authorize(..., 0xa, ...)`, `0xfffffff00785b09c: mov w19, #0x6`.)
   - `_exec_mach_imgact` sees `lret == 8 != 11` and terminates `initproc` with `os_reason_create(9, 1)`.

2. **`LC_MAIN` without `LC_LOAD_DYLINKER` (`build_diagnostic_run.py` / stripped `70,208`-byte binaries)**:
   - `_load_main` (`0xfffffff00785a490`) at `0xfffffff00785a5e8..fc`: when `result->entry_point == 0`, it ORs **`0x22`** into `[x19, #0x44]`, setting bit 1 (`0x2`, `needs_dynlinker`).
   - `_parse_machfile` at `0xfffffff0078584b0..8508`: explicitly checks `dylinker_command == NULL && (flags & 0x2) != 0`, sets **`w8 = 0x4` (`LOAD_BADMACHO`)**, skips `_load_dylinker`, and returns **`4`** via `0xfffffff007858504..53c`.
   - `_exec_mach_imgact` sees `lret == 4 != 11` and **also** panics at `0xfffffff0077e1f7c` with `namespace 9 code 0x1`.

By contrast, static binaries using **`LC_UNIXTHREAD`** (without `LC_MAIN` or `LC_LOAD_DYLINKER`) do not enter `_load_main` or `_load_dylinker` and load cleanly when `exec_check_permissions` and code signing pass.

---

## 3. Cross-Run & Local Artifact Comparison

| Run / Artifact | Loader / Cmdline / Ramdisk | `/sbin/launchd` Format & Size | Mode / Permissions | Outcome / Status |
| :--- | :--- | :--- | :--- | :--- |
| **Run 28** ([run28_extracted_logs.txt](file:///C:/Users/patry/Desktop/redmi7aios/out/run28_extracted_logs.txt)) & on-device `boot` (`#83`, `#84`) | `loader.efi=0x14800`, `cmdline=0x111`, no `resident`; APFS `40 files, 21 dirs, 66 blocks` (`91bde04e3c41b2c7...`) | `70,224` B Mach-O (`LC_MAIN` + `LC_LOAD_DYLINKER /usr/lib/dyld` + `LC_CODE_SIGNATURE`), matching [extracted_ramdisk_launchd.bin](file:///C:/Users/patry/Desktop/redmi7aios/extracted_ramdisk_launchd.bin) (`sha256` `4e16f553cb819665`) | Executable | **Panic** at `24.35s` (`_psignal_internal` `0xfffffff0077e1f7c`, `namespace 9 code 0x1`): `_load_dylinker` returns `8` (`LOAD_NODYLD`) |
| **Run 23** & **Run 24 (Boot 1)** | Same stale `loader.efi=0x14800`, `cmdline=0x111` | Same `70,224` B dynamic Mach-O | Executable | **Panic** at `~24s`: identical `0xfffffff0077e1f7c` / `namespace 9 code 0x1` |
| **Diagnostic stripped builds**: [init_diag_final](file:///C:/Users/patry/Desktop/willow-hackios/out/init_diag_final) (`cc08c3ba600ba23b`), [verify_ramdisk_launchd.bin](file:///C:/Users/patry/Desktop/redmi7aios/verify_ramdisk_launchd.bin) (`a012d31226189169`), [test_static_stripped.bin](file:///C:/Users/patry/Desktop/redmi7aios/test_static_stripped.bin) | Built via [build_diagnostic_run.py](file:///C:/Users/patry/Desktop/willow-hackios-userland/build_diagnostic_run.py) | `70,208` B Mach-O (`LC_MAIN` `entryoff 1296`, `LC_LOAD_DYLINKER` stripped) | — | **Known `namespace 9 code 0x1` trap**: `_load_main` sets `flags \|= 0x22`, `_parse_machfile` returns `4` (`LOAD_BADMACHO`) |
| **Run 25** & [willow-ios-trinket.img](file:///C:/Users/patry/Desktop/redmi7aios/out/willow-ios-trinket.img) (`2026-11-22 16:29:47`, `7,925,760` B) | `loader.efi=0x14c00`, `cmdline=0x111`, no `resident`; ramdisk `071e1c56d0300daa` (`40 files, 21 dirs, 1 symlink, 66 blocks`) | `86,736` B static Mach-O (`LC_UNIXTHREAD` + `LC_CODE_SIGNATURE`, `sha256` `59109a8be413b8c3`), p0 SHA-256 LE `[0x8674990, 0x1eac9a28]` matches Run 25 `cs_validate_page` actual hash (`=== INIT BUILD: Nov 22 2026 16:29:45 ===`) | `100755` (`+x`) | **`init` started** without `SIGKILL` |
| **Run 26** ([run26_extracted_logs.txt](file:///C:/Users/patry/Desktop/redmi7aios/out/run26_extracted_logs.txt)) & **Run 27** ([run27_extracted_logs.txt](file:///C:/Users/patry/Desktop/redmi7aios/out/run27_extracted_logs.txt)) | Working static ramdisk payload | [init_final_static](file:///C:/Users/patry/Desktop/willow-hackios/out/init_final_static) (`86,736` B `LC_UNIXTHREAD` + `LC_CODE_SIGNATURE`, `sha256` `2e8fc50e0c4028cd`); p0 SHA-256 LE `[0xa4f7bdf3, 0x4aee57a7, 0x7b6d5bdc, 0xba659990, 0x8a13a0b4]` matches Run 26/27 `cs_validate_page` actual hash | `100755` (`+x`) | **`init` started** without `SIGKILL` |
| **Current local image**: [willow-ios-trinket.img](file:///C:/Users/patry/Desktop/willow-hackios/out/willow-ios-trinket.img) (`2026-11-26 19:10:40`, `7,966,720` B) + [root.apfs](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/root.apfs) (`ccfebdbf8e7c2b82`) | `loader.efi=0x14c00`, `resident=0x400000`, `cmdline=0x166`; APFS `42 files, 21 dirs, 0 symlinks, 75 blocks` | `52,256` B `LC_UNIXTHREAD` ([init](file:///C:/Users/patry/Desktop/willow-hackios-userland/prebuilt/userland/init), `sha256` `0e2e63e737049a6b`) | **`100666` (`-rw-rw-rw-`, no `+x`!)** | **Latent `EACCES` (`13`)**: fails `exec_check_permissions` (`0x77c0f1c..28`) before `_exec_mach_imgact`; also lacks `redwood -> .` symlink |
| [new_ramdisk.apfs](file:///C:/Users/patry/Desktop/willow-hackios/out/new_ramdisk.apfs) (`2026-11-22 17:17:46`, `1e1dba2512b2ecb3`) | APFS `40 files, 21 dirs, 1 symlink, 66 blocks` | `52,256` B `LC_UNIXTHREAD` | **`100666` (`-rw-rw-rw-`, no `+x`!)** | **Latent `EACCES` (`13`)** for the same reason |

*(Root cause of `mode 100666` in APFS images: [mkapfs.py](file:///C:/Users/patry/Desktop/willow-hackios-userland/tools/apfs/mkapfs.py#L125-L167) `read_tree` reads Windows NTFS `os.lstat().st_mode` (`100666`) and only overrides permissions when `--manifest` specifies executable modes.)*

---

## 4. Actionable Takeaways

1. **Reflash `boot` (`mmcblk0p72`) and `esp.img` (`cache`/`mmcblk0p82`)** once a fixed image is built so the device no longer boots the stale Run 23/24 `0x14800` payload and Choice 1 `cmdline` (`0x111`).
2. **Use `LC_UNIXTHREAD` for standalone ramdisk `/sbin/launchd`** (e.g., [init_final_static](file:///C:/Users/patry/Desktop/willow-hackios/out/init_final_static) or [prebuilt/userland/init](file:///C:/Users/patry/Desktop/willow-hackios-userland/prebuilt/userland/init)): never ship `LC_MAIN` + `LC_LOAD_DYLINKER /usr/lib/dyld` without `/usr/lib/dyld`, and never strip `LC_LOAD_DYLINKER` from an `LC_MAIN` binary (`build_diagnostic_run.py` pattern).
3. **Fix APFS executable modes before flashing** [willow-ios-trinket.img](file:///C:/Users/patry/Desktop/willow-hackios/out/willow-ios-trinket.img) / [root.apfs](file:///C:/Users/patry/Desktop/willow-hackios-userland/userland/root.apfs): ensure `/sbin/{init,launchd,launchd.darwin,launchd.ios,stage0}` receive `mode 100755` via `--manifest` in `mkapfs.py` (and verify with [apfs.py](file:///C:/Users/patry/Desktop/willow-hackios-userland/tools/apfs/apfs.py)) so `exec_check_permissions` does not reject PID 1 with `EACCES` (`errno 13`).
