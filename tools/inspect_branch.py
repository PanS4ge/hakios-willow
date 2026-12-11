import struct, capstone

with open(r'C:\Users\patry\Desktop\willow-hackios\prebuilt\mach.development.bcm2837', 'rb') as f:
    data = f.read()

hdr = data[:32]
magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved = struct.unpack('<IIIIIIII', hdr)
pos = 32
segments = []
for _ in range(ncmds):
    cmd, cmdsize = struct.unpack('<II', data[pos:pos+8])
    if cmd == 0x19: # LC_SEGMENT_64
        segname = data[pos+8:pos+24].strip(b'\x00').decode('latin1')
        vmaddr, vmsize, fileoff, filesize = struct.unpack('<QQQQ', data[pos+24:pos+56])
        segments.append((segname, vmaddr, vmsize, fileoff, filesize))
    pos += cmdsize

def va_to_off(va):
    for segname, vmaddr, vmsize, fileoff, filesize in segments:
        if vmaddr <= va < vmaddr + vmsize:
            return fileoff + (va - vmaddr)
    return None

def get_str(va):
    off = va_to_off(va)
    if off is None or off >= len(data): return 'NONE'
    end = data.find(b'\x00', off)
    return data[off:end].decode('latin1', errors='ignore')

str_va = 0xfffffff007078000 + 0x404
print(f'String at {hex(str_va)}: "{get_str(str_va)}"')

str2_va = 0xfffffff00709f000 + 0x235
print(f'String at {hex(str2_va)}: "{get_str(str2_va)}"')

addrs = [
    0xfffffff00709f000 + 0x1d7,
    0xfffffff00709f000 + 0x22c,
    0xfffffff00709f000 + 0x403,
    0xfffffff00709f000 + 0x201,
]
for a in addrs:
    print(f'{hex(a)}: "{get_str(a)}"')

target = 0xfffffff007451fc8
off = va_to_off(target)
print(f'do_cacheid at {hex(target)} (file {hex(off)}):')
md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
for insn in md.disasm(data[off:off+200], target):
    print(f'{hex(insn.address)}: {insn.mnemonic} {insn.op_str}')
    if insn.mnemonic == 'ret':
        break
