import struct

with open(r'C:\Users\patry\Desktop\willow-hackios\out\willow_dt.bin', 'rb') as f:
    buf = f.read()

def parse_node(off=0, indent=0):
    if off >= len(buf):
        return None, off
    nprops, nchildren = struct.unpack_from('<II', buf, off)
    curr = off + 8
    props = {}
    for i in range(nprops):
        pname = buf[curr:curr+32].split(b'\x00')[0].decode('latin1')
        plen, = struct.unpack_from('<I', buf, curr+32)
        pval = buf[curr+36:curr+36+plen]
        props[pname] = pval
        curr += 36 + ((plen + 3) & ~3)
    
    node_name = props.get('name', b'unknown').decode('latin1').rstrip('\x00')
    print('  ' * indent + f'[{hex(off)}] Node: "{node_name}" (props={nprops}, children={nchildren})')
    
    child_nodes = []
    for _ in range(nchildren):
        cname, curr = parse_node(curr, indent + 1)
        child_nodes.append(cname)
        
    return node_name, curr

parse_node()
