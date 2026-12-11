import struct, os, sys

def make_esp_fat16(output_path, loader_efi_path, total_size_mb=16):
    loader_data = open(loader_efi_path, 'rb').read()
    loader_size = len(loader_data)
    
    sector_size = 512
    sectors_per_cluster = 4 # 2048 bytes per cluster
    cluster_size = sector_size * sectors_per_cluster
    
    total_sectors = (total_size_mb * 1024 * 1024) // sector_size
    reserved_sectors = 1
    num_fats = 2
    root_entries = 512
    root_dir_sectors = (root_entries * 32) // sector_size # 32 sectors
    
    # Calculate data clusters
    # total = reserved + num_fats * fat_sectors + root_dir_sectors + data_sectors
    # Let fat_sectors = 32
    fat_sectors = 32
    data_sectors = total_sectors - (reserved_sectors + num_fats * fat_sectors + root_dir_sectors)
    total_clusters = data_sectors // sectors_per_cluster
    
    img = bytearray(total_sectors * sector_size)
    
    # --- Sector 0: Boot Sector (BPB) ---
    bpb = bytearray(512)
    bpb[0:3] = b'\xEB\x3C\x90' # JMP short + NOP
    bpb[3:11] = b'MSDOS5.0'
    struct.pack_into('<H', bpb, 11, sector_size)
    bpb[13] = sectors_per_cluster
    struct.pack_into('<H', bpb, 14, reserved_sectors)
    bpb[16] = num_fats
    struct.pack_into('<H', bpb, 17, root_entries)
    struct.pack_into('<H', bpb, 19, total_sectors if total_sectors < 65536 else 0)
    bpb[21] = 0xF8 # Media descriptor (Fixed disk)
    struct.pack_into('<H', bpb, 22, fat_sectors)
    struct.pack_into('<H', bpb, 24, 32) # Sectors per track
    struct.pack_into('<H', bpb, 26, 64) # Heads
    struct.pack_into('<I', bpb, 28, 0)  # Hidden sectors
    struct.pack_into('<I', bpb, 32, total_sectors if total_sectors >= 65536 else 0)
    bpb[36] = 0x80 # Drive number
    bpb[37] = 0    # Reserved
    bpb[38] = 0x29 # Extended boot signature
    struct.pack_into('<I', bpb, 39, 0x12345678) # Volume ID
    bpb[43:54] = b'EFI SYSTEM ' # Volume label (11 bytes)
    bpb[54:62] = b'FAT16   '    # File system type (8 bytes)
    bpb[510:512] = b'\x55\xAA'
    
    img[0:512] = bpb
    
    # --- FAT Setup ---
    fat1_offset = reserved_sectors * sector_size
    fat2_offset = fat1_offset + fat_sectors * sector_size
    root_dir_offset = fat2_offset + fat_sectors * sector_size
    data_offset = root_dir_offset + root_dir_sectors * sector_size
    
    def set_fat(cluster, val):
        for base in [fat1_offset, fat2_offset]:
            struct.pack_into('<H', img, base + cluster * 2, val)
            
    # Cluster 0 and 1 are reserved
    set_fat(0, 0xFFF8)
    set_fat(1, 0xFFFF)
    
    # We will allocate:
    # Cluster 2: directory "EFI"
    # Cluster 3: directory "BOOT" inside "EFI"
    # Cluster 4..N: file "BOOTAA64.EFI" inside "BOOT"
    set_fat(2, 0xFFFF) # end of chain for EFI dir
    set_fat(3, 0xFFFF) # end of chain for BOOT dir
    
    loader_clusters = (loader_size + cluster_size - 1) // cluster_size
    curr_cluster = 4
    for i in range(loader_clusters):
        c = 4 + i
        next_c = 0xFFFF if i == loader_clusters - 1 else c + 1
        set_fat(c, next_c)
        
    def write_cluster(cluster_num, data):
        c_off = data_offset + (cluster_num - 2) * cluster_size
        img[c_off:c_off + len(data)] = data
        
    # --- Root Directory: entry for "EFI" ---
    root_entry = bytearray(32)
    root_entry[0:11] = b'EFI        '
    root_entry[11] = 0x10 # Directory
    struct.pack_into('<H', root_entry, 26, 2) # First cluster = 2
    img[root_dir_offset:root_dir_offset + 32] = root_entry
    
    # --- Cluster 2: "EFI" Directory containing "." and ".." and "BOOT" ---
    efi_dir = bytearray(cluster_size)
    # "."
    d_dot = bytearray(32)
    d_dot[0:11] = b'.          '
    d_dot[11] = 0x10
    struct.pack_into('<H', d_dot, 26, 2)
    efi_dir[0:32] = d_dot
    # ".."
    d_dotdot = bytearray(32)
    d_dotdot[0:11] = b'..         '
    d_dotdot[11] = 0x10
    struct.pack_into('<H', d_dotdot, 26, 0) # root is 0
    efi_dir[32:64] = d_dotdot
    # "BOOT"
    d_boot = bytearray(32)
    d_boot[0:11] = b'BOOT       '
    d_boot[11] = 0x10
    struct.pack_into('<H', d_boot, 26, 3) # First cluster = 3
    efi_dir[64:96] = d_boot
    write_cluster(2, efi_dir)
    
    # --- Cluster 3: "BOOT" Directory containing "." and ".." and "BOOTAA64.EFI" ---
    boot_dir = bytearray(cluster_size)
    # "."
    b_dot = bytearray(32)
    b_dot[0:11] = b'.          '
    b_dot[11] = 0x10
    struct.pack_into('<H', b_dot, 26, 3)
    boot_dir[0:32] = b_dot
    # ".."
    b_dotdot = bytearray(32)
    b_dotdot[0:11] = b'..         '
    b_dotdot[11] = 0x10
    struct.pack_into('<H', b_dotdot, 26, 2)
    boot_dir[32:64] = b_dotdot
    # "BOOTAA64.EFI"
    b_file = bytearray(32)
    b_file[0:11] = b'BOOTAA64EFI'
    b_file[11] = 0x20 # Archive / Normal file
    struct.pack_into('<H', b_file, 26, 4) # First cluster = 4
    struct.pack_into('<I', b_file, 28, loader_size)
    boot_dir[64:96] = b_file
    write_cluster(3, boot_dir)
    
    # --- Cluster 4..N: write loader_data ---
    for i in range(loader_clusters):
        c = 4 + i
        chunk = loader_data[i * cluster_size:(i + 1) * cluster_size]
        write_cluster(c, chunk)
        
    with open(output_path, 'wb') as f:
        f.write(img)
    print(f'Wrote FAT16 image to {output_path} ({len(img)} bytes)')

if __name__ == '__main__':
    loader = r'C:\Users\patry\Desktop\willow-hackios\xnuloader\loader.efi'
    out = r'C:\Users\patry\Desktop\willow-hackios\out\esp.img'
    make_esp_fat16(out, loader)
