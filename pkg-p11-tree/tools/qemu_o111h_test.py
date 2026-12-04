#!/usr/bin/env python3
"""QEMU o111h: probe144 V2 freeze hunt - on timeout, dump every vCPU's
registers through the QEMU monitor (info registers) plus a short
disassembly at each RIP, so the frozen CPU's actual execution point is
captured before the VM dies."""
import os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from qemu_o138smp_test import Boot, check, checks
import qemu_o138smp_test as base


def mon(b, c, timeout=3.0):
    """Send an HMP command and return its reply (Boot.cmd discards it)."""
    b.drain()
    b.s.sendall((c + "\n").encode())
    buf = b""
    t0 = time.time()
    b.s.settimeout(0.3)
    while time.time() - t0 < timeout:
        try:
            chunk = b.s.recv(65536)
        except OSError:
            chunk = b""
        if chunk:
            buf += chunk
            if buf.rstrip().endswith(b"(qemu)"):
                break
    return buf.decode("utf-8", errors="replace")


def cpu_dump(b):
    out = []
    for cpu in range(4):
        mon(b, f"cpu {cpu}")
        regs = mon(b, "info registers")
        out.append(f"--- CPU {cpu} ---\n{regs}")
    return "\n".join(out)


def main():
    HERE = os.path.dirname(os.path.abspath(__file__))
    ROOT = os.path.dirname(HERE)
    TMP = base.TMP
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    print(f"ext2 disk: {TMP}/ext2-data.raw", flush=True)
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO111H,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /p144 2\n")
        ok = b.wait_for("P144 V2 DONE", 150, m)
        seg = b.serial()[m:]
        check("M2_DONE", ok)
        check("M2_OK", "P144 V2 DONE OK" in seg)
        check("M2_NO_KFAULT", "kernel fault" not in seg)
        if not ok:
            dump = cpu_dump(b)
            print("===== CPU DUMP (frozen) =====", flush=True)
            print(dump, flush=True)
            with open(os.path.join(TMP, "cpudump.txt"), "w") as fh:
                fh.write(dump)
    finally:
        b.stop()
    print(f"O111H RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
