#!/usr/bin/env python3
"""Phase-2 exFAT test disk: same small-file layout as the phase-1
disk (HELLO.TXT, DIR1/NESTED.TXT, Chinese-named file) but WITHOUT
the two big files, leaving ~5.4 GB free so the guest write test can
grow its own >4 GiB file. Reuses the phase-1 maker's Vol/make_set,
which fsck.exfat has already validated."""
import argparse, importlib.util, subprocess, sys
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "m1", str(Path(__file__).with_name("make_exfat_test_disk.py")))
m1 = importlib.util.module_from_spec(spec); spec.loader.exec_module(m1)


def populate(part_path):
    with open(part_path, 'r+b') as img:
        v = m1.Vol(img)
        cb = v.cb
        hello_cl = v.alloc_run(1)
        utf8_cl = v.alloc_run(1)
        dir1_cl = v.alloc_run(1)
        v.fat_set(dir1_cl, 0xFFFFFFFF)
        nested_cl = v.alloc_run(1)
        v.write_at(0, hello_cl, m1.HELLO)
        v.write_at(0, utf8_cl, m1.UTF8DATA)
        v.write_at(0, nested_cl, m1.NESTED)
        dir1 = bytearray(cb)
        s = m1.make_set("NESTED.TXT", 0x20, nested_cl, len(m1.NESTED), True)
        dir1[:len(s)] = s
        img.seek(v.cl_lba(dir1_cl)); img.write(dir1)
        sets = b"".join([
            m1.make_set("HELLO.TXT", 0x20, hello_cl, len(m1.HELLO), True),
            m1.make_set("DIR1", 0x10, dir1_cl, cb, False),
            m1.make_set(m1.UTF8NAME, 0x20, utf8_cl, len(m1.UTF8DATA), True),
        ])
        slot = None
        for off in range(0, len(v.root), 32):
            if v.root[off] == 0: slot = off; break
        assert slot is not None and slot + len(sets) <= len(v.root)
        v.root[slot:slot + len(sets)] = sets
        v.flush_meta()
        print(f"geometry: cluster={cb}B clusters={v.nclusters} root_cl={v.root_cl}")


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
    if r.returncode != 0:
        print(r.stdout); print(r.stderr); sys.exit("fsck.exfat did not pass")
    m1.gpt_wrap(part, a.out)
    Path(part).unlink()


if __name__ == '__main__':
    main()
