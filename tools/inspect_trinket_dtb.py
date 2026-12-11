import struct
import sys
import os

FDT_BEGIN_NODE = 0x1
FDT_END_NODE = 0x2
FDT_PROP = 0x3
FDT_NOP = 0x4
FDT_END = 0x9

class FDTParser:
    def __init__(self, data):
        self.data = data
        (self.magic, self.totalsize, self.off_dt_struct,
         self.off_dt_strings, self.off_mem_rsvmap, self.version,
         self.last_comp_version, self.boot_cpuid_phys,
         self.size_dt_strings, self.size_dt_struct) = struct.unpack('>IIIIIIIIII', data[:40])
        assert self.magic == 0xd00dfeed, f"Invalid magic: {hex(self.magic)}"

    def get_string(self, offset):
        s_off = self.off_dt_strings + offset
        end = self.data.find(b'\x00', s_off)
        if end == -1:
            return ""
        return self.data[s_off:end].decode('latin1', errors='replace')

    def parse(self):
        curr = self.off_dt_struct
        stack = []
        root = {'name': '/', 'props': {}, 'children': {}}
        current_node = None

        while curr < self.off_dt_struct + self.size_dt_struct:
            token, = struct.unpack('>I', self.data[curr:curr+4])
            curr += 4

            if token == FDT_BEGIN_NODE:
                end = self.data.find(b'\x00', curr)
                name = self.data[curr:end].decode('latin1', errors='replace')
                curr = (end + 4) & ~3
                new_node = {'name': name if name else '/', 'props': {}, 'children': {}}
                if not stack:
                    root = new_node
                else:
                    stack[-1]['children'][new_node['name']] = new_node
                stack.append(new_node)
            elif token == FDT_END_NODE:
                if stack:
                    current_node = stack.pop()
            elif token == FDT_PROP:
                plen, nameoff = struct.unpack('>II', self.data[curr:curr+8])
                curr += 8
                val = self.data[curr:curr+plen]
                curr = (curr + plen + 3) & ~3
                pname = self.get_string(nameoff)
                if stack:
                    stack[-1]['props'][pname] = val
            elif token == FDT_NOP:
                continue
            elif token == FDT_END:
                break
            else:
                print(f"Unknown token {hex(token)} at offset {hex(curr-4)}")
                break
        return root

parser = FDTParser(open(r'C:\Users\patry\Desktop\willow-hackios\prebuilt\uefi\willow_stock_trinket.dtb', 'rb').read())
root = parser.parse()
print(f"Root name: {root['name']}, Children count: {len(root['children'])}")
for k in root['children']:
    print(f"  Child: {k}")

print("\n--- Root Properties ---")
for k, v in root['props'].items():
    print(f"  {k}: {v[:64]}")

if 'chosen' in root['children']:
    print("\n--- /chosen Node ---")
    chosen = root['children']['chosen']
    for k, v in chosen['props'].items():
        print(f"  {k}: {v}")

if 'reserved-memory' in root['children']:
    print("\n--- /reserved-memory Node ---")
    rsv = root['children']['reserved-memory']
    for k, v in rsv['children'].items():
        print(f"  Reserved node: {k}")
        for pk, pv in v['props'].items():
            if pk == 'reg':
                print(f"    reg ({len(pv)} bytes): {pv.hex()}")
                if len(pv) == 16:
                    a, s = struct.unpack('>QQ', pv)
                    print(f"      Addr: {hex(a)}, Size: {hex(s)}")
                elif len(pv) == 8:
                    a, s = struct.unpack('>II', pv)
                    print(f"      Addr: {hex(a)}, Size: {hex(s)}")
            else:
                print(f"    {pk}: {pv[:32]}")
