#!/bin/bash
# willow-qemu-disk.sh: /private/var on the flash (var_disk=1) tried without the phone, in QEMU on the build machine.
#
#   WILLOW_BUILD_HOST=root@HOST tools/willow-qemu-disk.sh new                    a disk laid out as willow's, no volumes yet
#   ...                                                   loader                 another loader onto that disk
#   ...                                                   volumes                the two empty volumes into it (willow-disk.sh --files)
#   ...                                                   run NAME 'RC' [SECS] [KILL]
#       the loader and the kernel in prebuilt/, with RC ("line;line;...") in place of launchd, until it halts; KILL: the
#       machine is switched off after a "round N is written" of disk_test that came KILL seconds after the first
#
# The loader is the real one with one thing more: it offers userdata of that disk to the kernel as it does on the phone
# (-DQEMU_WILLOW_DISK). init, var_store and the kernel are the very ones for the phone. Logs: out/qemu/NAME.log
set -eu -o pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
H=${WILLOW_BUILD_HOST:?the machine with qemu-system-aarch64, as root@HOST}
R=${WILLOW_QEMU_DIR:-/root/willow-build/qemu-disk}
Q=out/qemu
U=../willow-hackios-userland
[ -d userland/src ] && U=.
mkdir -p $Q

loader() {
	LLVM=${LLVM:-/c/Program Files/LLVM/bin}
	"$LLVM/clang" --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar \
		-mgeneral-regs-only -O1 -Wall -Wextra -Wno-unused-parameter -DQEMU_WILLOW_DISK -c xnuloader/loader.c -o $Q/loader.obj
	"$LLVM/lld-link" /subsystem:efi_application /entry:efi_main /nodefaultlib /base:${LOADER_BASE:-0x62000000} /out:$Q/loader.efi $Q/loader.obj
	python - <<'PY'
import sys
sys.path.insert(0, 'tools')
from make_esp_fat import make_esp_fat16
make_esp_fat16('out/qemu/esp.img', 'out/qemu/loader.efi')
PY
	ssh $H "mkdir -p $R"
	scp -q $Q/esp.img $H:$R/
}

case ${1:-} in
loader)
	loader
	ssh $H "cd $R && dd if=esp.img of=disk.img bs=512 seek=4096 conv=notrunc status=none"
	;;
new)
	loader
	ssh $H "cd $R && rm -f disk.img && truncate -s \$(( (244285407 + 2048) * 512 )) disk.img && sgdisk -a 1 \
		-n 1:4096:36863 -t 1:EF00 -c 1:esp \
		-n 4:40960:172031 -c 4:logdump \
		-n 2:10059776:19496959 -t 2:97d7b011-54da-4835-b3c4-917ad6e73d74 -u 2:5508e144-ce3d-4d8a-a359-46c5df63f862 -c 2:system \
		-n 3:19496960:244285406 -t 3:1b81e7e6-f50d-419b-a739-2aeef8da3335 -u 3:4738432d-9ba4-6c5c-cc65-0ba2c9dbb5cf -c 3:userdata \
		disk.img && dd if=esp.img of=disk.img bs=512 seek=4096 conv=notrunc status=none && sgdisk -p disk.img | tail -4"
	;;
volumes)
	bash tools/willow-disk.sh --files
	scp -q out/willow-disk/{jb,data}.{head,tail} $H:$R/
	at=$(( 19496960 / 8 ))          # userdata, in blocks of 4096
	ssh $H "cd $R && w() { dd if=\$1 of=disk.img bs=4096 seek=\$(( $at + \$2 )) conv=notrunc status=none; } &&
		w jb.head $(( (24 << 30) / 4096 )) && w jb.tail $(( (28 << 30) / 4096 - 1 )) &&
		w data.head $(( (28 << 30) / 4096 )) && w data.tail $(( 115091684864 / 4096 - 1 )) && echo volumes written"
	;;
run)
	NAME=$2 RC=$3 SECS=${4:-400} KILL=${5:-0}
	RC="$RC" U=$U python - <<'PY'
import os, shutil, subprocess, sys
U, Q = os.environ['U'], 'out/qemu'
mkapfs = os.path.join(U, 'tools', 'apfs', 'mkapfs.py')
root = os.path.join(Q, 'root')
shutil.rmtree(root, ignore_errors=True)
shutil.copytree(os.path.join(U, 'userland', 'root'), root)
for p in ('init', 'launchd', 'launchd.ios', 'launchd.darwin'):
    shutil.copy2(os.path.join(U, 'userland', 'obj', 'init'), os.path.join(root, 'sbin', p))
for p in ('var_store', 'disk_test', 'willow_boot'):
    shutil.copy2(os.path.join(U, 'userland', 'obj', p), os.path.join(root, 'bin', p))
open(os.path.join(root, 'etc', 'rc'), 'w', newline='\n').write(os.environ['RC'].replace(';', '\n') + '\n')
lines = open(os.path.join(U, 'userland', 'root.manifest'), encoding='utf-8').read()
open(os.path.join(Q, 'root.manifest'), 'w', encoding='utf-8', newline='\n').write(lines + '100755\t0\t0\tbin/disk_test\n')
# the boot volume, with what the switch to the iOS volume would have put under /private
fb = os.path.join(Q, 'flashboot')
shutil.rmtree(fb, ignore_errors=True)
dirs = ['sbin', 'redwood', 'dev', 'flash', 'private', 'private/var', 'private/preboot', 'private/preboot/jb-rw', 'private/preboot/jb',
        'private/preboot/jb/usr', 'private/preboot/jb/usr/bin', 'private/preboot/jb/var', 'private/preboot/jb/var/mobile',
        'private/preboot/jb/var/mobile/Library', 'private/preboot/jb/var/lib', 'private/preboot/jb/var/lib/apt']
for d in dirs:
    os.makedirs(os.path.join(fb, d))
shutil.copy2(os.path.join(U, 'prebuilt', 'userland', 'stage0'), os.path.join(fb, 'sbin', 'launchd'))
out = [f'40755\t0\t0\t{d}\n' for d in dirs] + ['100755\t0\t0\tsbin/launchd\n']
for n in range(40):
    f = f'private/preboot/jb/usr/bin/tool{n}'
    open(os.path.join(fb, f), 'w').write(f'tool {n}\n' * 50)
    out.append(f'100755\t0\t0\t{f}\n')
open(os.path.join(Q, 'flashboot.manifest'), 'w', encoding='utf-8', newline='\n').writelines(out)
for img, name, d in (('root.apfs', 'redwood', root), ('flashboot.apfs', 'Boot', fb)):
    path = os.path.join(Q, img)
    if os.path.exists(path):
        os.remove(path)
    r = subprocess.run([sys.executable, mkapfs, '-z', '-o', path, f'{name}={d},manifest={os.path.join(Q, img[:-5])}.manifest'],
                       capture_output=True, text=True)
    if not os.path.exists(path):
        sys.exit(r.stdout + r.stderr)
PY
	python xnuloader/mkpayload.py -o $Q/payload.bin kernel=prebuilt/mach.development.bcm2837 ramdisk=$Q/root.apfs \
		resident=$Q/flashboot.apfs --cmdline "bootcpu=1 core=1 cpus=${CPUS:-1} rd=md0 ufs=2 ufs_write=1 var_store=1 var_disk=${VAR_DISK:-1} \
loader_return_after=$SECS epoch=$(date +%s) cs_enforcement_disable=1 amfi_get_out_of_my_way=1 ${MORE_ARGS:-}" | tail -1
	scp -q $Q/payload.bin $H:$R/
	ssh $H "cd $R && cp /usr/share/kvm/edk2-arm-vars.fd vars.fd && { nice -n 19 ionice -c3 timeout $(( SECS + 90 )) qemu-system-aarch64 \
		-M virt,gic-version=3 -cpu cortex-a76 -smp $(( ${CPUS:-1} + 1 )) -m 4G -accel tcg,tb-size=256 \
		-drive if=pflash,format=raw,readonly=on,file=/usr/share/kvm/edk2-aarch64-code.fd -drive if=pflash,format=raw,file=vars.fd \
		-drive file=disk.img,format=raw,if=virtio -device loader,file=payload.bin,addr=0xF0000000,force-raw=on \
		-device ramfb -display none -serial file:serial.log -monitor none -no-reboot > qemu.out 2>&1 & q=\$!; echo \$q > qemu.pid;
		first=; while kill -0 \$q 2>/dev/null; do
			sleep 1
			if [ $KILL -gt 0 ] && grep -aq 'round .* is written' serial.log; then
				first=\${first:-\$SECONDS}
				[ \$(( SECONDS - first )) -ge $KILL ] && { echo 'SWITCHED OFF'; pkill -9 -P \$q; kill -9 \$q; break; }
			fi
			grep -aqE 'init: done|panic\(cpu' serial.log && grep -aqE 'the kernel came back|THE KERNEL|kernel returned|result' serial.log &&
				{ sleep 3; pkill -P \$q; break; }
		done; cat qemu.out; }"
	scp -q $H:$R/serial.log $Q/$NAME.log
	echo "out/qemu/$NAME.log: $(wc -l < $Q/$NAME.log) lines"
	;;
*) sed -n 2,15p "$0"; exit 2 ;;
esac
