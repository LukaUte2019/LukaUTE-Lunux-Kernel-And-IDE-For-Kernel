#!/usr/bin/env python3
"""Replace existing WINCON32/64 files in the LukaUTE FAT32 USB image."""
from __future__ import annotations
import argparse
import shutil
import struct
from pathlib import Path

SECTOR = 512
FAT_MASK = 0x0FFFFFFF

def u16(buf: bytes, off: int) -> int:
    return struct.unpack_from('<H', buf, off)[0]
def u32(buf: bytes, off: int) -> int:
    return struct.unpack_from('<I', buf, off)[0]

def update(src: Path, dst: Path, x86: Path, x64: Path) -> None:
    shutil.copyfile(src, dst)
    with dst.open('r+b') as f:
        mbr = f.read(SECTOR)
        if mbr[510:512] != b'\x55\xaa':
            raise SystemExit('Invalid MBR signature')
        part_start = None
        for i in range(4):
            e = mbr[446 + i*16:446 + (i+1)*16]
            if e[4] in (0x0B, 0x0C):
                part_start = u32(e, 8)
                break
        if part_start is None:
            raise SystemExit('No FAT32 partition found in MBR')
        f.seek(part_start * SECTOR)
        bpb = f.read(SECTOR)
        if bpb[510:512] != b'\x55\xaa':
            raise SystemExit('Invalid FAT32 boot sector')
        bps = u16(bpb, 11)
        spc = bpb[13]
        reserved = u16(bpb, 14)
        fats = bpb[16]
        fatsz = u32(bpb, 36)
        root = u32(bpb, 44) & FAT_MASK
        if bps != SECTOR or not spc or not fats or not fatsz:
            raise SystemExit('Unsupported FAT32 geometry')
        cluster_bytes = bps * spc
        fat_offsets = [ (part_start + reserved + i*fatsz) * SECTOR for i in range(fats) ]
        data_start_sector = part_start + reserved + fats*fatsz

        def read_fat(cluster: int) -> int:
            f.seek(fat_offsets[0] + cluster*4)
            return struct.unpack('<I', f.read(4))[0] & FAT_MASK

        def write_fat(cluster: int, value: int) -> None:
            for off in fat_offsets:
                f.seek(off + cluster*4)
                f.write(struct.pack('<I', value & FAT_MASK))

        def cluster_offset(cluster: int) -> int:
            lba = data_start_sector + (cluster - 2) * spc
            return lba * SECTOR

        def chain(first: int) -> list[int]:
            out, seen, current = [], set(), first
            while current >= 2 and current < 0x0FFFFFF8:
                if current in seen:
                    raise SystemExit('FAT cluster chain cycle')
                seen.add(current)
                out.append(current)
                nxt = read_fat(current)
                if nxt >= 0x0FFFFFF8:
                    break
                current = nxt
            return out

        root_chain = chain(root)
        entries = []
        for cl in root_chain:
            f.seek(cluster_offset(cl))
            blob = f.read(cluster_bytes)
            for off in range(0, len(blob), 32):
                e = blob[off:off+32]
                if not e or e[0] == 0:
                    break
                if e[0] == 0xE5 or e[11] == 0x0F or (e[11] & 0x08):
                    continue
                entries.append((cl, off, bytearray(e)))

        targets = {
            b'WINCON32EXE': x86.read_bytes(),
            b'WINCON64EXE': x64.read_bytes(),
        }
        for short_name, data in targets.items():
            found = None
            for cl, off, ent in entries:
                if bytes(ent[:11]) == short_name:
                    found = (cl, off, ent)
                    break
            if found is None:
                raise SystemExit(f'Missing existing FAT32 entry {short_name!r}')
            dir_cluster, dir_off, ent = found
            first_cluster = ((u16(ent, 20) << 16) | u16(ent, 26)) & FAT_MASK
            old_size = u32(ent, 28)
            clusters = chain(first_cluster)
            needed = (len(data) + cluster_bytes - 1) // cluster_bytes
            if len(data) != old_size or needed > len(clusters):
                raise SystemExit(f'{short_name.decode()}: size/cluster count changed; refusing unsafe in-place replacement')
            remaining = data
            for cl in clusters[:needed]:
                chunk = remaining[:cluster_bytes]
                remaining = remaining[len(chunk):]
                f.seek(cluster_offset(cl))
                f.write(chunk.ljust(cluster_bytes, b'\0'))
            # Preserve file metadata and update archive attribute.
            ent[11] |= 0x20
            f.seek(cluster_offset(dir_cluster) + dir_off)
            f.write(ent)
            print(f'Updated {short_name.decode()} ({len(data)} bytes; clusters {clusters[:needed]})')

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('source', type=Path)
    ap.add_argument('destination', type=Path)
    ap.add_argument('pe32', type=Path)
    ap.add_argument('pe64', type=Path)
    a = ap.parse_args()
    update(a.source, a.destination, a.pe32, a.pe64)
