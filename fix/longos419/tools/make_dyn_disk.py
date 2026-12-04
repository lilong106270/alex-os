#!/usr/bin/env python3
"""O58: NVMe test disk for dynamic-linking scouting.

Same GPT/FAT32/WAL layout as make_geph_disk.py, carrying:
  /DYNHELLO   dynamic musl test binary (PT_INTERP "/LD.SO")
  /LD.SO      the musl dynamic loader (libc.so)
  /LIBG.SO    a shared library the binary needs (absolute DT_NEEDED)
  /LIB/LIBC.SO  copy of the loader for the "libc.so" search path
Usage: make_dyn_disk.py --bin dynhello --ld ld.so --lib libg.so --out disk.raw
"""
import argparse, struct, uuid, zlib
from pathlib import Path
S = 512
PART_START = 2048
PART_SECTORS = 131072
TOTAL = PART_START + PART_SECTORS + 2048
RESERVED = 32
FATS = 2
SPF = 1024
DATA_REL = RESERVED + FATS * SPF
WAL_START = 12
WAL_SECTORS = 10

def p16(b, o, v): struct.pack_into('<H', b, o, v)
def p32(b, o, v): struct.pack_into('<I', b, o, v)
def p64(b, o, v): struct.pack_into('<Q', b, o, v)
def crc(b): return zlib.crc32(b) & 0xffffffff

def gpt_header(current, backup, entries_lba, entry_crc):
    h = bytearray(S); h[:8] = b'EFI PART'; p32(h, 8, 0x10000); p32(h, 12, 92)
    p64(h, 24, current); p64(h, 32, backup); p64(h, 40, 34); p64(h, 48, TOTAL - 34)
    h[56:72] = uuid.UUID('41100000-0000-4000-8000-000000000411').bytes_le
    p64(h, 72, entries_lba); p32(h, 80, 128); p32(h, 84, 128); p32(h, 88, entry_crc)
    p32(h, 16, crc(h[:92])); return h

def create(out, files, libdir_files):
    """files: list of (name83, bytes) for the root; libdir_files: same for /LIB."""
    out = Path(out); out.parent.mkdir(parents=True, exist_ok=True)
    clusters = {}   # name -> (first_cluster, nclusters)
    nxt = 3         # cluster 2 = root dir
    for name, data in files + libdir_files:
        n = (len(data) + S - 1) // S
        clusters[name] = (nxt, n)
        nxt += n
    lib_cluster = nxt; nxt += 1
    mbr = bytearray(S); mbr[446 + 4] = 0xEE; p32(mbr, 446 + 8, 1)
    p32(mbr, 446 + 12, min(TOTAL - 1, 0xffffffff)); mbr[510:512] = b'\x55\xaa'
    entries = bytearray(128 * 128); e = entries[:128]
    e[:16] = uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le
    e[16:32] = uuid.UUID('41100000-0000-4000-8000-000000000412').bytes_le
    struct.pack_into('<QQQ', e, 32, PART_START, PART_START + PART_SECTORS - 1, 0)
    nm = 'Alex OS Dyn Data'.encode('utf-16le'); e[56:56 + len(nm)] = nm
    entries[:128] = e
    ec = crc(entries); backup_entries = TOTAL - 33
    boot = bytearray(S); boot[:3] = b'\xeb\x58\x90'; boot[3:11] = b'ALEXOS  '
    p16(boot, 11, 512); boot[13] = 1; p16(boot, 14, RESERVED); boot[16] = FATS
    p16(boot, 17, 0); p16(boot, 19, 0); boot[21] = 0xf8; p16(boot, 22, 0)
    p16(boot, 24, 63); p16(boot, 26, 255); p32(boot, 28, PART_START)
    p32(boot, 32, PART_SECTORS); p32(boot, 36, SPF); p16(boot, 40, 0)
    p16(boot, 42, 0); p32(boot, 44, 2); p16(boot, 48, 1); p16(boot, 50, 6)
    boot[64] = 0x80; boot[66] = 0x29; p32(boot, 67, 0x41100411)
    boot[71:82] = b'ALEXOS DATA'; boot[82:90] = b'FAT32   '; boot[510:512] = b'\x55\xaa'
    fsinfo = bytearray(S); p32(fsinfo, 0, 0x41615252); p32(fsinfo, 484, 0x61417272)
    p32(fsinfo, 488, PART_SECTORS - DATA_REL - (nxt - 3)); p32(fsinfo, 492, nxt)
    p32(fsinfo, 508, 0xaa550000)
    wal = bytearray(S); p32(wal, 0, 0x314c4157); p32(wal, 4, 1)
    p64(wal, 8, WAL_START); p32(wal, 16, WAL_SECTORS); p32(wal, 508, crc(wal[:508]))
    fat = bytearray(SPF * S)
    p32(fat, 0, 0x0ffffff8); p32(fat, 4, 0xffffffff); p32(fat, 8, 0x0fffffff)
    def chain(first, n):
        for i in range(n):
            p32(fat, (first + i) * 4, first + i + 1 if i < n - 1 else 0x0fffffff)
    for name, data in files + libdir_files:
        first, n = clusters[name]; chain(first, n)
    chain(lib_cluster, 1)
    def entry(buf, off, name83, attr, first, size):
        buf[off:off + 11] = name83; buf[off + 11] = attr
        p16(buf, off + 20, (first >> 16) & 0xffff); p16(buf, off + 26, first & 0xffff)
        p32(buf, off + 28, size)
    root = bytearray(S)
    off = 0
    for name, data in files:
        first, _ = clusters[name]
        entry(root, off, name, 0x20, first, len(data)); off += 32
    entry(root, off, b'LIB        ', 0x10, lib_cluster, 0)
    lib = bytearray(S)
    entry(lib, 0, b'.          ', 0x10, lib_cluster, 0)
    entry(lib, 32, b'..         ', 0x10, 2, 0)
    off = 64
    for name, data in libdir_files:
        first, _ = clusters[name]
        entry(lib, off, name, 0x20, first, len(data)); off += 32
    with out.open('wb') as f:
        f.truncate(TOTAL * S)
        def wr(lba, data): f.seek(lba * S); f.write(data)
        wr(0, mbr); wr(1, gpt_header(1, TOTAL - 1, 2, ec)); wr(2, entries)
        wr(backup_entries, entries); wr(TOTAL - 1, gpt_header(TOTAL - 1, 1, backup_entries, ec))
        wr(PART_START, boot); wr(PART_START + 1, fsinfo)
        wr(PART_START + 6, boot); wr(PART_START + 7, fsinfo)
        wr(PART_START + WAL_START, wal)
        wr(PART_START + RESERVED, fat); wr(PART_START + RESERVED + SPF, fat)
        wr(PART_START + DATA_REL, root)
        for name, data in files + libdir_files:
            first, _ = clusters[name]
            f.seek((PART_START + DATA_REL + (first - 2)) * S); f.write(data)
        f.seek((PART_START + DATA_REL + (lib_cluster - 2)) * S); f.write(lib)
    print(f'dyn disk: {out}')

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', required=True)
    ap.add_argument('--ld', required=True)
    ap.add_argument('--lib', required=True)
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    ld = Path(a.ld).read_bytes()
    create(a.out,
           [(b'DYNHELLO   ', Path(a.bin).read_bytes()),
            (b'LD      SO ', ld),
            (b'LIBG    SO ', Path(a.lib).read_bytes())],
           [(b'LIBC    SO ', ld)])
