#!/usr/bin/env python3
"""O50: NVMe test disk variant carrying GEPH.BIN in the FAT32 root.

Same GPT/FAT32/WAL layout as make_nvme_test_disk.py, plus one root
file with a contiguous cluster chain in both FATs.
Usage: make_geph_disk.py --bin /path/geph4-client --out /path/disk.raw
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

RESOLV = b'nameserver 10.0.2.3\n'

def create(out, payload: bytes, name83: bytes):
    out = Path(out); out.parent.mkdir(parents=True, exist_ok=True)
    nclusters = (len(payload) + S - 1) // S
    first_cluster = 3                     # cluster 2 is the root dir
    etc_cluster = first_cluster + nclusters
    resolv_cluster = etc_cluster + 1
    cache_cluster = resolv_cluster + 1    # O51: /CACHE — short-name dir for Geph's credential cache (LFN mkdir not supported)
    cache_clusters = 8                    # chained: sqlite needs db + -journal + -wal + -shm LFN slot runs, each within one dir sector
    assert cache_cluster + cache_clusters < PART_SECTORS - DATA_REL
    mbr = bytearray(S); mbr[446 + 4] = 0xEE; p32(mbr, 446 + 8, 1)
    p32(mbr, 446 + 12, min(TOTAL - 1, 0xffffffff)); mbr[510:512] = b'\x55\xaa'
    entries = bytearray(128 * 128); e = entries[:128]
    e[:16] = uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le
    e[16:32] = uuid.UUID('41100000-0000-4000-8000-000000000412').bytes_le
    struct.pack_into('<QQQ', e, 32, PART_START, PART_START + PART_SECTORS - 1, 0)
    nm = 'LongOS NVMe Data'.encode('utf-16le'); e[56:56 + len(nm)] = nm
    entries[:128] = e
    ec = crc(entries); backup_entries = TOTAL - 33
    boot = bytearray(S); boot[:3] = b'\xeb\x58\x90'; boot[3:11] = b'LONGOS  '
    p16(boot, 11, 512); boot[13] = 1; p16(boot, 14, RESERVED); boot[16] = FATS
    p16(boot, 17, 0); p16(boot, 19, 0); boot[21] = 0xf8; p16(boot, 22, 0)
    p16(boot, 24, 63); p16(boot, 26, 255); p32(boot, 28, PART_START)
    p32(boot, 32, PART_SECTORS); p32(boot, 36, SPF); p16(boot, 40, 0)
    p16(boot, 42, 0); p32(boot, 44, 2); p16(boot, 48, 1); p16(boot, 50, 6)
    boot[64] = 0x80; boot[66] = 0x29; p32(boot, 67, 0x41100411)
    boot[71:82] = b'LONGOS DATA'; boot[82:90] = b'FAT32   '; boot[510:512] = b'\x55\xaa'
    fsinfo = bytearray(S); p32(fsinfo, 0, 0x41615252); p32(fsinfo, 484, 0x61417272)
    p32(fsinfo, 488, PART_SECTORS - DATA_REL - 1 - nclusters); p32(fsinfo, 492, 3 + nclusters)
    p32(fsinfo, 508, 0xaa550000)
    wal = bytearray(S); p32(wal, 0, 0x314c4157); p32(wal, 4, 1)
    p64(wal, 8, WAL_START); p32(wal, 16, WAL_SECTORS); p32(wal, 508, crc(wal[:508]))
    fat = bytearray(SPF * S)
    p32(fat, 0, 0x0ffffff8); p32(fat, 4, 0xffffffff); p32(fat, 8, 0x0fffffff)
    for i in range(nclusters):
        nxt = first_cluster + i + 1 if i < nclusters - 1 else 0x0fffffff
        p32(fat, (first_cluster + i) * 4, nxt)
    p32(fat, etc_cluster * 4, 0x0fffffff)
    p32(fat, resolv_cluster * 4, 0x0fffffff)
    for k in range(cache_clusters):
        nxt = cache_cluster + k + 1 if k < cache_clusters - 1 else 0x0fffffff
        p32(fat, (cache_cluster + k) * 4, nxt)
    root = bytearray(S)
    root[0:11] = name83
    root[11] = 0x20                          # archive
    p16(root, 20, (first_cluster >> 16) & 0xffff)
    p16(root, 26, first_cluster & 0xffff)
    p32(root, 28, len(payload))
    e2 = 32
    root[e2:e2 + 11] = b'ETC        '
    root[e2 + 11] = 0x10                     # directory
    p16(root, e2 + 20, (etc_cluster >> 16) & 0xffff)
    p16(root, e2 + 26, etc_cluster & 0xffff)
    etc = bytearray(S)
    etc[0:11] = b'.          '; etc[11] = 0x10
    p16(etc, 20, (etc_cluster >> 16) & 0xffff); p16(etc, 26, etc_cluster & 0xffff)
    etc[32:43] = b'..         '; etc[43] = 0x10
    etc[64:75] = b'RESOLV  CONF'; etc[75] = 0x20
    p16(etc, 84, (resolv_cluster >> 16) & 0xffff); p16(etc, 90, resolv_cluster & 0xffff)
    p32(etc, 92, len(RESOLV))
    e3 = 64
    root[e3:e3 + 11] = b'CACHE      '
    root[e3 + 11] = 0x10                     # directory
    p16(root, e3 + 20, (cache_cluster >> 16) & 0xffff)
    p16(root, e3 + 26, cache_cluster & 0xffff)
    cache = bytearray(S)
    cache[0:11] = b'.          '; cache[11] = 0x10
    p16(cache, 20, (cache_cluster >> 16) & 0xffff); p16(cache, 26, cache_cluster & 0xffff)
    cache[32:43] = b'..         '; cache[43] = 0x10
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
        f.seek((PART_START + DATA_REL + (first_cluster - 2)) * S)
        f.write(payload)
        f.seek((PART_START + DATA_REL + (etc_cluster - 2)) * S)
        f.write(etc)
        f.seek((PART_START + DATA_REL + (resolv_cluster - 2)) * S)
        f.write(RESOLV)
        f.seek((PART_START + DATA_REL + (cache_cluster - 2)) * S)
        f.write(cache)
        f.write(bytes(S * (cache_clusters - 1)))   # remaining CACHE dir clusters: empty sectors
    print(f'geph disk: {out} ({len(payload)} payload bytes, {nclusters} clusters)')

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', required=True)
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    create(a.out, Path(a.bin).read_bytes(), b'GEPH    BIN')
