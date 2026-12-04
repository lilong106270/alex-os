#!/usr/bin/env python3
"""QEMU o130: sb feature-word offset fix.
The test volume is patched BEFORE boot so incompat (sb+96) has FILETYPE
set while ro_compat (sb+100) has LARGE_FILE clear -- the combination the
old code misread (it read incompat from sb+100, so has_ft came out false
and guest-written dirents lost their file_type byte). The probe creates
/o130t/f1; after shutdown the host parses the image and checks dirent
byte 7 in ext2-spec values (1=regular, 2=dir -- NOT Linux d_type 8/4):
2 for the dir entry, 1 for the file entry."""
import os, struct, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP

PART = 2048 * 512  # GPT partition start (matches make_ext2_root.py)

def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def u16(b, o): return struct.unpack_from("<H", b, o)[0]

def patch_sb(path):
    with open(path, "r+b") as fh:
        fh.seek(PART + 1024)
        sb = bytearray(fh.read(1024))
        inc, ro = u32(sb, 96), u32(sb, 100)
        print(f"SB-BEFORE incompat=0x{inc:x} ro_compat=0x{ro:x}", flush=True)
        sb[96:100] = struct.pack("<I", inc | 0x2)
        sb[100:104] = struct.pack("<I", ro & ~0x2)
        fh.seek(PART + 1024)
        fh.write(sb)
        inc2, ro2 = u32(sb, 96), u32(sb, 100)
        print(f"SB-AFTER  incompat=0x{inc2:x} ro_compat=0x{ro2:x}", flush=True)
        assert inc2 & 0x2 and not (ro2 & 0x2)

def parse_dirent_byte7(path):
    """Return (dir_entry_byte7, file_entry_byte7) for /o130t and /o130t/f1."""
    with open(path, "rb") as fh:
        fh.seek(PART + 1024)
        sb = fh.read(1024)
        bs = 1024 << u32(sb, 24)
        ipg = u32(sb, 40)
        isz = u16(sb, 88)
        gd_off = PART + (2048 if bs == 1024 else bs)
        fh.seek(gd_off)
        gd = fh.read(32)
        itable = u32(gd, 8)
        def inode(n):
            fh.seek(PART + itable * bs + (n - 1) * isz)
            return fh.read(isz)
        def dir_scan(ino, want):
            raw = inode(ino)
            blk = u32(raw, 40)  # i_block[0]
            fh.seek(PART + blk * bs)
            data = fh.read(bs)
            off = 0
            while off + 8 <= bs:
                cino = u32(data, off)
                reclen = u16(data, off + 4)
                nlen = data[off + 6]
                if reclen < 8 or (reclen & 3):
                    break
                if cino and 0 < nlen <= 127:
                    name = data[off + 8:off + 8 + nlen].decode("utf-8", "replace")
                    if name == want:
                        return cino, data[off + 7]
                off += reclen
            return None, None
        dino, dbyte = dir_scan(2, "o130t")
        assert dino, "o130t entry not found in root dir"
        fino, fbyte = dir_scan(dino, "f1")
        assert fino, "f1 entry not found in /o130t"
        return dbyte, fbyte

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    patch_sb(f"{TMP}/ext2-data.raw")
    b = Boot(drives(), "o130")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        b.type_text("lxrun /p165\n")
        dl = time.time() + 300
        done = False
        while time.time() < dl:
            if "P165 DONE" in b.serial():
                done = True; break
            time.sleep(2)
        time.sleep(3)
        print("DONE:", done, flush=True)
        print("\n".join(ln for ln in b.serial().splitlines() if ln.startswith("P165 ")), flush=True)
        if not done:
            return 1
    finally:
        b.stop()
    dbyte, fbyte = parse_dirent_byte7(f"{TMP}/ext2-data.raw")
    print(f"DIRENT-BYTE7 dir={dbyte} (want 2) file={fbyte} (want 1, ext2-spec values)", flush=True)
    ok = (dbyte == 2 and fbyte == 1)
    print("O130 RESULT:", "PASS" if ok else "FAIL", flush=True)
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
