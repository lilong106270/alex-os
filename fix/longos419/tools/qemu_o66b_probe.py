#!/usr/bin/env python3
"""o66b wedge probe: reproduce the pipestress iteration-0 exec wedge,
then interrogate the frozen guest through the QEMU monitor:
register samples (is RIP moving? user or kernel?), disassembly at
RIP, and a screendump (is the desktop clock still ticking?)."""
import os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o66_test import Boot  # noqa: E402  (reuses class + TMP/log setup)
import qemu_o66_test as o66mod  # noqa: E402

ROOT = os.path.dirname(HERE)


def mon(b, c, settle=0.6):
    """Send an HMP command and RETURN its output (Boot.cmd discards it)."""
    try:
        b.s.sendall((c + "\n").encode())
    except OSError:
        return "<send failed>"
    time.sleep(settle)
    out = b""
    b.s.settimeout(0.3)
    try:
        while True:
            chunk = b.s.recv(65536)
            if not chunk:
                break
            out += chunk
    except OSError:
        pass
    return out.decode("utf-8", errors="replace")


def main():
    tree = os.environ.get("ANDROID_TREE", os.path.expanduser("~/workspace/.scratch-a2/bionic"))
    tmp = o66mod.TMP
    subprocess.check_call(["musl-gcc", "-static", "-O2", "-o",
                           os.path.join(tree, "system/bin/pipestress"),
                           os.path.join(HERE, "pipestress.c")])
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{tmp}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_android_disk.py"),
                           "--root", tree, "--out", f"{tmp}/android-data.raw"])
    dbglog = f"{tmp}/qemu-dbg.log"
    real_popen = subprocess.Popen

    def patched(args, **kw):
        args = list(args)
        if args and "qemu-system" in str(args[0]):
            args += ["-D", dbglog, "-d", "int,cpu_reset,guest_errors"]
        return real_popen(args, **kw)

    subprocess.Popen = patched
    try:
        b = Boot([
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={tmp}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={tmp}/android-data.raw",
            "-device", "nvme,serial=LONGOSO60,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        ])
    finally:
        subprocess.Popen = real_popen
    try:
        print("MOUNTED:", b.wait_for("[NVMe STORAGE] READY: GPT/FAT32/WAL writable", 180), flush=True)
        time.sleep(30)
        m = len(b.serial())
        b.type_text("lxrun /system/bin/pipestress 6\n")
        started = b.wait_for("[RACE] exec begin", 240, m)
        print("EXEC-BEGIN seen:", started, flush=True)
        # Give the exec a chance to finish; if the serial stops moving, probe.
        progressed = b.wait_for("PS-STEP 0 forkB", 180, m)
        print("PROGRESSED to forkB:", progressed, flush=True)
        b.wait_for("PS-DONE", 240, m)
        try:
            with open(dbglog, "rb") as fh:
                dlines = fh.read().decode("utf-8", errors="replace").splitlines()
            pf = [x for x in dlines if "v=0e" in x or "v=0d" in x]
            print("user/kernel faults seen:", len(pf), flush=True)
            for x in pf[-6:]:
                print("  ", x.strip(), flush=True)
        except OSError as e:
            print("dbg read fail:", e, flush=True)
        if not progressed:
            print("=== WEDGE PROBE ===", flush=True)
            print("qemu host process poll (None=alive):", b.p.poll(), flush=True)
            raw = mon(b, "info status", 1.0)
            print("info status raw:", repr(raw[:300]), flush=True)
            for i in range(3):
                regs = mon(b, "info registers", 0.8)
                if i == 0:
                    print("registers raw head:", repr(regs[:400]), flush=True)
                rip = re.search(r"RIP=([0-9a-f]+)", regs)
                rsp = re.search(r"RSP=([0-9a-f]+)", regs)
                print(f"sample{i}: RIP={rip.group(1) if rip else '?'} RSP={rsp.group(1) if rsp else '?'}", flush=True)
                dis = mon(b, "x /6i $pc", 0.8)
                print("disasm:", " | ".join(x.strip() for x in dis.splitlines() if "0x" in x)[:400], flush=True)
                time.sleep(2)
            shot = f"{tmp}/wedge.ppm"
            print(mon(b, f"screendump {shot}", 1.2)[:100], flush=True)
            print("screendump saved:", shot, os.path.exists(shot), flush=True)
            ser = b.serial()
            print("serial tail:", ser[-600:].replace("\r", ""), flush=True)
            try:
                with open(dbglog, "rb") as fh:
                    lines = fh.read().decode("utf-8", errors="replace").splitlines()
                keep = [x for x in lines if ("v=" in x or "check_exception" in x
                        or "Triple" in x or "CR2" in x or "IP=" in x)]
                print("qemu -d int tail:", flush=True)
                for x in keep[-25:]:
                    print("  ", x.strip(), flush=True)
            except OSError as e:
                print("no qemu dbg log:", e, flush=True)
    finally:
        b.stop()
    print("PROBE DONE", flush=True)


if __name__ == "__main__":
    main()
