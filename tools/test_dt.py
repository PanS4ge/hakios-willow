import struct

class DTWriter:
    def __init__(self):
        self.buf = bytearray()
        self.counts = [] # list of [props_pos, children_pos, nprops, nchildren]
        self.depth = 0

    def prop(self, name, val):
        if self.depth == 0:
            raise ValueError("No open node")
        name_bytes = name.encode('ascii')[:32].ljust(32, b'\x00')
        val_len = len(val)
        padded_len = (val_len + 3) & ~3
        val_padded = val + b'\x00' * (padded_len - val_len)
        
        self.buf += name_bytes
        self.buf += struct.pack('<I', val_len)
        self.buf += val_padded

        # increment nprops
        self.counts[-1][2] += 1
        pos = self.counts[-1][0]
        struct.pack_into('<I', self.buf, pos, self.counts[-1][2])

    def prop_str(self, name, s):
        self.prop(name, s.encode('ascii') + b'\x00')

    def prop_u32(self, name, v):
        self.prop(name, struct.pack('<I', v))

    def prop_u64(self, name, v):
        self.prop(name, struct.pack('<Q', v))

    def begin(self, name):
        if self.depth > 0:
            self.counts[-1][3] += 1
            pos = self.counts[-1][1]
            struct.pack_into('<I', self.buf, pos, self.counts[-1][3])
        
        pos = len(self.buf)
        self.buf += struct.pack('<II', 0, 0) # nprops, nchildren
        self.counts.append([pos, pos + 4, 0, 0])
        self.depth += 1
        self.prop_str("name", name)

    def end(self):
        self.counts.pop()
        self.depth -= 1

def parse_dt_node(buf, offset=0, indent=0):
    if offset >= len(buf):
        return None, offset
    nprops, nchildren = struct.unpack_from('<II', buf, offset)
    curr = offset + 8
    props = {}
    for _ in range(nprops):
        pname = buf[curr:curr+32].split(b'\x00')[0].decode('latin1')
        plen, = struct.unpack_from('<I', buf, curr+32)
        pval = buf[curr+36:curr+36+plen]
        props[pname] = pval
        curr += 36 + ((plen + 3) & ~3)
    
    node_name = props.get('name', b'unknown').decode('latin1').rstrip('\x00')
    print('  ' * indent + f'Node: {node_name} (props={nprops}, children={nchildren}, off={hex(offset)})')
    for k, v in props.items():
        if k != 'name':
            print('  ' * (indent + 1) + f'Prop: {k} (len={len(v)})')
    
    children = []
    for _ in range(nchildren):
        child, curr = parse_dt_node(buf, curr, indent + 1)
        children.append(child)
        
    return node_name, curr

print('DT Parser ready')
