#!/usr/bin/env python3
"""O56 phase 2 acceptance: exFAT writes with the /ALEXWAL journal (2b).

Phase A (guest): boot with the phase-2 disk (small files only, ~5.4 GB
free), run `exfatwtest`: create/read a small file, grow /BIGW.BIN past
4 GiB via sparse ranged writes (markers at 0, 2 GiB, straddling the
4 GiB boundary, and at 4 GiB+1 MiB), read everything back including a
zero hole check, then mkdir/create/rename/unlink/rmdir in a subdir.
Phase B (guest): reboot on the same disk, `exfatwverify` re-reads
/BIGW.BIN (persistence).
Phase C (host): extract the partition and run fsck.exfat - an
independent implementation must find the guest-written volume clean.

TMP MUST live on a disk-backed filesystem (not /tmp tmpfs): the hole
zeroing materializes ~4 GiB inside the sparse disk image. Set
LONGOS_O56B_DIR to override the scratch location."""
import os, struct, subprocess, sys, time
SCRATCH = os.environ.get("LONGOS_O56B_DIR",
                         os.path.expanduser("~/workspace/.scratch-o56b"))
os.makedirs(SCRATCH, exist_ok=True)
# Must be set before importing qemu_o56_test: its TMP (boot staging +
# serial log) lands under LONGOS_QEMU_LOG_DIR - on the disk-backed
# scratch dir the evidence survives a VM replacement, unlike /tmp.
os.environ["LONGOS_QEMU_LOG_DIR"] = SCRATCH
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qemu_o56_test as O

IMG = os.path.join(SCRATCH, "exfat2.img")

results = []
def check(name, ok):
    results.append((name, bool(ok)))
    print(("PASS " if ok else "FAIL "), name, flush=True)

BOOT = os.path.join(SCRATCH, "boot.raw")

def drives():
    return ["-drive", f"if=ide,index=0,media=disk,format=raw,file={BOOT}",
            "-drive", f"if=none,id=d1,format=raw,file={IMG}",
            "-device", "nvme,serial=LONGOS56B,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1"]

def main():
    if not os.path.exists(IMG):
        r = subprocess.run([sys.executable, "tools/make_exfat_test_disk2.py",
                            "--out", IMG], capture_output=True, text=True)
        print(r.stdout[-500:], r.stderr[-300:])
        assert r.returncode == 0, "phase-2 disk build failed"
    here = os.path.dirname(os.path.abspath(__file__))
    subprocess.check_call([sys.executable, os.path.join(here, "make_uefi_disk.py"),
                           "--efi", os.path.join(here, "..", "build", "BOOTX64.EFI"),
                           "--out", BOOT], stdout=subprocess.DEVNULL)
    # ---- Phase A: write test in the guest
    b = O.Boot(drives())
    try:
        s = b.serial()
        check("MOUNTED_RO", b.wait_for("GPT/exFAT read-only", 240))
        b.type_text("exfatwalinit\n")
        check("WALINIT", b.wait_for("[EXFAT WAL] provisioned; volume writable", 300))
        # Clear leftovers from an interrupted earlier run (missing
        # files just print an error line, which is harmless).
        for f in ("/BIGW.BIN", "/W1.TXT", "/W2.TXT", "/WDIR/N.TXT", "/WDIR"):
            b.type_text(f"rm {f}\n")
            time.sleep(1.5)
        b.type_text("exfatwtest\n")
        check("CREATE", b.wait_for("[EXFATW TEST] create ok", 300))
        check("BIGWRITE", b.wait_for("[EXFATW TEST] bigwrite ok", 2400))
        check("BIGREAD", b.wait_for("[EXFATW TEST] bigread ok", 600))
        check("OPS", b.wait_for("[EXFATW TEST] ops ok", 600))
        check("WTEST_PASS", b.wait_for("[EXFATW TEST] PASS", 120))
        s = b.serial()
        check("NO_TRIPLE", "Triple fault" not in s and "TRIPLE" not in s)
    finally:
        b.stop()
    if not all(ok for _, ok in results):
        print("phase A failed; skipping reboot/fsck"); return finish()
    # ---- Phase B: reboot, verify persistence
    b = O.Boot(drives())
    try:
        check("REMOUNT_RW", b.wait_for("GPT/exFAT writable", 240))
        check("JOURNAL_ACTIVE", b.wait_for("exFAT writable via /ALEXWAL journal", 60))
        b.type_text("exfatwverify\n")
        check("VERIFY_PASS", b.wait_for("[EXFATW VERIFY] PASS", 600))
    finally:
        b.stop()
    # ---- Phase C: independent host-side fsck of the guest-written volume
    with open(IMG, "rb") as f:
        f.seek(512)
        hdr = f.read(512)
        part_lba = struct.unpack_from("<Q", hdr, 72)[0]
        nparts = struct.unpack_from("<I", hdr, 80)[0]
        f.seek(part_lba * 512)
        ent = f.read(128 * nparts)
        start = None
        for k in range(nparts):
            e = ent[k * 128:(k + 1) * 128]
            if e[:16] == b"\x00" * 16: continue
            start = struct.unpack_from("<Q", e, 32)[0]
            end = struct.unpack_from("<Q", e, 40)[0]
            break
    assert start, "no GPT partition found"
    part = os.path.join(SCRATCH, "part.img")
    subprocess.run(["dd", f"if={IMG}", f"of={part}", "bs=1M",
                    f"skip={start * 512 // (1024 * 1024)}",
                    f"count={(end - start + 1) * 512 // (1024 * 1024)}",
                    "conv=sparse"], check=True, capture_output=True)
    r = subprocess.run(["fsck.exfat", "-n", part], capture_output=True, text=True)
    print((r.stdout + r.stderr)[-400:])
    check("HOST_FSCK_CLEAN", r.returncode == 0)
    return finish()

def finish():
    npass = sum(1 for _, ok in results if ok)
    print(f"O56C RESULT: {npass}/{len(results)} PASS")
    return 0 if npass == len(results) else 1

if __name__ == "__main__":
    sys.exit(main())
