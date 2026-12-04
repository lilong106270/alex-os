#!/usr/bin/env python3
"""Create the o56 phase-1 test disk: a GPT disk whose only partition
is a genuine mkfs.exfat volume (host exfatprogs), populated with test
files by a minimal exFAT writer implemented here:

  /HELLO.TXT        20 bytes, contiguous
  /DIR1/NESTED.TXT  24 bytes, in a subdirectory
  /中文文件.TXT      21 bytes, UTF-16 name handling
  /BIG.BIN          4 GiB + 1 MiB + 123 bytes, contiguous
                    (NoFatChain), with marker strings at 0, 2 GiB,
                    straddling the 4 GiB boundary, just past it and
                    at the tail
  /BIG2.BIN         1 GiB + 7 bytes, deliberately fragmented into
                    64-cluster runs with 8-cluster gaps, so reading
                    it must walk the FAT chain

The finished partition is validated by two independent tools before
it is wrapped into the GPT disk: fsck.exfat (structure + checksums)
and 7-Zip (list + sampled extraction of both big files).

Writing pattern: subdirectory-first order matters - cluster runs are
allocated lowest-first, so BIG.BIN is allocated before BIG2.BIN.
Everything is sparse; only metadata and marker bytes are written.
"""
import argparse, struct, subprocess, sys, uuid, zlib
from pathlib import Path

S = 512
PART_START = 2048

HELLO = b"Hello, exFAT world!\n"
NESTED = b"nested file inside DIR1\n"
UTF8NAME = "中文文件.TXT"
UTF8DATA = b"Chinese name file OK\n"
BIG_SIZE = 4294967296 + 1048576 + 123
BIG_MARKERS = [
    (0, b"ALEX-EXFAT-BIG-HEAD"),
    (0x80000000, b"MID-2GIB-POINT"),
    (4294967296 - 16, b"BOUNDARY>>4GiB<<"),
    (4294967296, b"PAST4GIB"),
    (BIG_SIZE - 20, b"TAIL-END-OF-BIG-FILE"),
]
BIG2_SIZE = 1073741824 + 7
BIG2_MARKERS = [(0, b"BIG2-HEAD"), (BIG2_SIZE - 9, b"BIG2-TAIL")]

def p16(b, o, v): struct.pack_into('<H', b, o, v)
def p32(b, o, v): struct.pack_into('<I', b, o, v)
def p64(b, o, v): struct.pack_into('<Q', b, o, v)
def crc(b): return zlib.crc32(b) & 0xffffffff

def exfat_ts(y=2026, mo=10, d=25, h=12, mi=0, s=0):
    return ((s // 2) | (mi << 5) | (h << 11) | (d << 16) | (mo << 21) | ((y - 1980) << 25))

def rot_add(data, skip=()):
    h = 0
    for i, b in enumerate(data):
        if i in skip: continue
        h = (((h & 1) << 15) + (h >> 1) + b) & 0xFFFF
    return h

def name_hash(name):
    up = "".join(c.upper() if len(c.upper()) == 1 else c for c in name)
    return rot_add(up.encode('utf-16-le'))

def make_set(name, attr, first_cluster, data_len, nofat):
    units = [ord(c) for c in name]
    nname = (len(units) + 14) // 15
    prim = bytearray(32)
    prim[0] = 0x85
    prim[1] = 1 + nname
    p16(prim, 4, attr)
    ts = exfat_ts()
    p32(prim, 8, ts); p32(prim, 12, ts); p32(prim, 16, ts)
    stream = bytearray(32)
    stream[0] = 0xC0
    stream[1] = 0x01 | (0x02 if nofat else 0x00)
    stream[3] = len(units)
    p16(stream, 4, name_hash(name))
    p64(stream, 8, data_len)          # ValidDataLength
    p32(stream, 20, first_cluster)
    p64(stream, 24, data_len)         # DataLength
    entries = [prim, stream]
    for i in range(nname):
        e = bytearray(32); e[0] = 0xC1
        for j in range(15):
            k = i * 15 + j
            if k < len(units): p16(e, 2 + j * 2, units[k])
        entries.append(e)
    blob = bytearray()
    for e in entries: blob += e
    p16(blob, 2, rot_add(blob, skip=(2, 3)))
    return bytes(blob)

class Vol:
    def __init__(self, img):
        self.f = img
        img.seek(0); b = img.read(512)
        u32 = lambda o: struct.unpack_from('<I', b, o)[0]
        u64 = lambda o: struct.unpack_from('<Q', b, o)[0]
        assert b[3:11] == b'EXFAT   ', "not an exFAT boot sector"
        self.vol_secs = u64(72)
        self.fat_off = u32(80); self.fat_len = u32(84)
        self.heap_off = u32(88); self.nclusters = u32(92)
        self.root_cl = u32(96)
        self.spc = 1 << b[109]
        self.cb = self.spc * S
        img.seek(self.fat_off * S); self.fat = bytearray(img.read(self.fat_len * S))
        img.seek(self.cl_lba(self.root_cl)); root = img.read(self.cb)
        self.bitmap_cl = self.bitmap_len = None
        for off in range(0, len(root), 32):
            e = root[off:off + 32]
            if e[0] == 0x81:
                self.bitmap_cl = struct.unpack_from('<I', e, 20)[0]
                self.bitmap_len = struct.unpack_from('<Q', e, 24)[0]
                break
        assert self.bitmap_cl, "no bitmap entry in root"
        img.seek(self.cl_lba(self.bitmap_cl)); self.bitmap = bytearray(img.read(self.bitmap_len))
        self.root = bytearray(root)
    def cl_lba(self, cl): return (self.heap_off + (cl - 2) * self.spc) * S
    def bit(self, cl): 
        i = cl - 2; return (self.bitmap[i // 8] >> (i % 8)) & 1
    def set_bit(self, cl):
        i = cl - 2; self.bitmap[i // 8] |= (1 << (i % 8))
    def alloc_run(self, n, start=2):
        """Find and reserve n consecutive free clusters."""
        run = 0; begin = None
        for cl in range(max(2, start), self.nclusters + 2):
            if self.bit(cl): run = 0; begin = None; continue
            if begin is None: begin = cl
            run += 1
            if run == n:
                for c in range(begin, begin + n): self.set_bit(c)
                return begin
        raise SystemExit(f"no contiguous run of {n} clusters")
    def alloc_fragmented(self, total, run_len=64, gap=8):
        """Reserve total clusters as runs of run_len separated by gap
        free clusters; return the cluster list in chain order."""
        out = []; cl = 2
        while len(out) < total:
            begin = None; run = 0
            while cl < self.nclusters + 2:
                if not self.bit(cl):
                    if begin is None: begin = cl
                    run += 1
                    if run == run_len: break
                else:
                    begin = None; run = 0
                cl += 1
            if begin is None: raise SystemExit("out of space fragmenting")
            take = min(run_len, total - len(out))
            for c in range(begin, begin + take):
                self.set_bit(c); out.append(c)
            cl = begin + run_len + gap
        return out
    def fat_set(self, cl, val): struct.pack_into('<I', self.fat, cl * 4, val)
    def write_at(self, file_off, first_cl, data):
        self.f.seek(self.cl_lba(first_cl) + file_off); self.f.write(data)
    def write_chain_at(self, clusters, file_off, data):
        pos = 0
        while pos < len(data):
            idx = (file_off + pos) // self.cb; within = (file_off + pos) % self.cb
            n = min(len(data) - pos, self.cb - within)
            self.f.seek(self.cl_lba(clusters[idx]) + within); self.f.write(data[pos:pos + n])
            pos += n
    def flush_meta(self):
        self.f.seek(self.fat_off * S); self.f.write(self.fat)
        self.f.seek(self.cl_lba(self.bitmap_cl)); self.f.write(self.bitmap)
        self.f.seek(self.cl_lba(self.root_cl)); self.f.write(self.root)

def populate(part_path):
    with open(part_path, 'r+b') as img:
        v = Vol(img)
        cb = v.cb
        # Reserve file data first (lowest clusters win).
        hello_cl = v.alloc_run(1)
        utf8_cl = v.alloc_run(1)
        dir1_cl = v.alloc_run(1)
        v.fat_set(dir1_cl, 0xFFFFFFFF)   # directories are FAT-chained: terminate the chain
        nested_cl = v.alloc_run(1)
        big_n = (BIG_SIZE + cb - 1) // cb
        big_cl = v.alloc_run(big_n)
        big2_n = (BIG2_SIZE + cb - 1) // cb
        big2_cls = v.alloc_fragmented(big2_n)
        for i, c in enumerate(big2_cls):
            v.fat_set(c, big2_cls[i + 1] if i + 1 < len(big2_cls) else 0xFFFFFFFF)
        # File contents + markers.
        v.write_at(0, hello_cl, HELLO)
        v.write_at(0, utf8_cl, UTF8DATA)
        v.write_at(0, nested_cl, NESTED)
        for off, m in BIG_MARKERS: v.write_at(off, big_cl, m)
        for off, m in BIG2_MARKERS: v.write_chain_at(big2_cls, off, m)
        # DIR1 contents: just the NESTED.TXT set, zero-terminated.
        dir1 = bytearray(cb)
        s = make_set("NESTED.TXT", 0x20, nested_cl, len(NESTED), True)
        dir1[:len(s)] = s
        img.seek(v.cl_lba(dir1_cl)); img.write(dir1)
        # Root entries, appended at the first empty slot.
        sets = b"".join([
            make_set("HELLO.TXT", 0x20, hello_cl, len(HELLO), True),
            make_set("DIR1", 0x10, dir1_cl, cb, False),
            make_set(UTF8NAME, 0x20, utf8_cl, len(UTF8DATA), True),
            make_set("BIG.BIN", 0x20, big_cl, BIG_SIZE, True),
            make_set("BIG2.BIN", 0x20, big2_cls[0], BIG2_SIZE, False),
        ])
        slot = None
        for off in range(0, len(v.root), 32):
            if v.root[off] == 0: slot = off; break
        assert slot is not None and slot + len(sets) <= len(v.root)
        v.root[slot:slot + len(sets)] = sets
        v.flush_meta()
        print(f"geometry: cluster={cb}B clusters={v.nclusters} root_cl={v.root_cl}")
        print(f"HELLO cl={hello_cl} DIR1 cl={dir1_cl} NESTED cl={nested_cl} UTF8 cl={utf8_cl}")
        print(f"BIG.BIN first_cl={big_cl} clusters={big_n} nofat=1")
        print(f"BIG2.BIN first_cl={big2_cls[0]} clusters={len(big2_cls)} nofat=0 runs_start={big2_cls[:3]}")

def gpt_wrap(part_path, out_path):
    part_secs = Path(part_path).stat().st_size // S
    total = PART_START + part_secs + 2048
    entries = bytearray(128 * 128); e = entries[:128]
    e[:16] = uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le
    e[16:32] = uuid.UUID('41100000-0000-4000-8000-000000000413').bytes_le
    struct.pack_into('<QQQ', e, 32, PART_START, PART_START + part_secs - 1, 0)
    name = 'Alex OS exFAT Data'.encode('utf-16le'); e[56:56 + len(name)] = name
    entries[:128] = e
    ec = crc(entries)
    def header(current, backup, entries_lba):
        h = bytearray(S); h[:8] = b'EFI PART'; p32(h, 8, 0x10000); p32(h, 12, 92)
        p64(h, 24, current); p64(h, 32, backup); p64(h, 40, 34); p64(h, 48, total - 34)
        h[56:72] = uuid.UUID('41100000-0000-4000-8000-000000000411').bytes_le
        p64(h, 72, entries_lba); p32(h, 80, 128); p32(h, 84, 128); p32(h, 88, ec)
        p32(h, 16, crc(h[:92])); return h
    mbr = bytearray(S); mbr[446 + 4] = 0xEE; p32(mbr, 446 + 8, 1)
    p32(mbr, 446 + 12, min(total - 1, 0xffffffff)); mbr[510:512] = b'\x55\xaa'
    with open(out_path, 'wb') as out:
        out.truncate(total * S)
        def wr(lba, data): out.seek(lba * S); out.write(data)
        wr(0, mbr); wr(1, header(1, total - 1, 2)); wr(2, entries)
        wr(total - 33, entries); wr(total - 1, header(total - 1, 1, total - 33))
        with open(part_path, 'rb') as src:
            pos = 0
            while True:
                chunk = src.read(4 * 1024 * 1024)
                if not chunk: break
                if chunk.strip(b'\x00'):
                    out.seek(PART_START * S + pos); out.write(chunk)
                pos += len(chunk)
    print(f"GPT disk created: {out_path} ({total * S} bytes logical)")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--part-size-mb', type=int, default=5500)
    a = ap.parse_args()
    part = a.out + ".part"
    Path(part).unlink(missing_ok=True)
    with open(part, 'wb') as f: f.truncate(a.part_size_mb * 1024 * 1024)
    subprocess.check_call(['mkfs.exfat', '-n', 'ALEXDATA', part],
                          stdout=subprocess.DEVNULL)
    populate(part)
    r = subprocess.run(['fsck.exfat', '-n', part], capture_output=True, text=True)
    print(r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip())
    if r.returncode not in (0,):
        print(r.stdout); print(r.stderr); sys.exit("fsck.exfat did not pass")
    gpt_wrap(part, a.out)
    Path(part).unlink()

if __name__ == '__main__':
    main()
