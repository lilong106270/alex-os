#!/usr/bin/env python3
"""o139 diagnostic #3 (not acceptance): boot the debug build, wait until
the serial shows the EHCI "arming" line (enumeration of device 1 done,
interrupt QH about to be linked), give it 20 s to park, then dump ALL
CPUs' registers and stacks through the monitor. The stack return
addresses identify exactly where each CPU is stuck."""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o139diag3-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"

ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07]*\x07|\r")

def mon_cmd(s, cmd, budget=10.0):
    s.sendall(cmd.encode() + b"\n")
    out = b""
    end = time.time() + budget
    last = time.time()
    while time.time() < end:
        try:
            d = s.recv(65536)
        except OSError:
            d = b""
        if d:
            out += d
            last = time.time()
            if out.count(b"(qemu)") >= 1 and len(out) > 200:
                break
        elif time.time() - last > 3.0:
            break
    return ANSI.sub("", out.decode(errors="replace"))

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    sock = f"{TMP}/mon.sock"
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSO139D3,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "ich9-usb-ehci1,id=ehci",
            "-device", "ich9-usb-uhci1,id=uhci1",
            "-device", "ich9-usb-uhci2,id=uhci2",
            "-device", "ich9-usb-uhci3,id=uhci3",
            "-device", "usb-kbd,bus=ehci.0",
            "-device", "usb-mouse,bus=ehci.0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
    t0 = time.time()
    armed_at = None
    while time.time() - t0 < 260:
        time.sleep(2)
        try:
            with open(LOG, "rb") as fh:
                data = fh.read().decode(errors="replace")
        except OSError:
            data = ""
        if "arming" in data and armed_at is None:
            armed_at = time.time() - t0
            print(f"ARMING seen at {armed_at:.0f}s; waiting 20 s to park",
                  flush=True)
        if armed_at is not None and time.time() - t0 > armed_at + 20:
            break
    print("=== monitor dump ===", flush=True)
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock)
        s.settimeout(2.0)
        mon_cmd(s, "", 3)
        regs = mon_cmd(s, "info registers", 15)
        with open(f"{TMP}/registers.txt", "w") as fh:
            fh.write(regs)
        cpus = re.findall(r"CPU#(\d+).*?RIP=([0-9a-f]{16}).*?RSP=([0-9a-f]{16})",
                          regs, re.S)
        for idx, rip, rsp in cpus:
            print(f"CPU#{idx} RIP={rip} RSP={rsp}", flush=True)
        for idx, rip, rsp in cpus:
            mon_cmd(s, f"cpu {idx}", 5)
            stk = mon_cmd(s, f"x/20gx {rsp}", 8)
            with open(f"{TMP}/stack{idx}.txt", "w") as fh:
                fh.write(stk)
            vals = re.findall(r"0x([0-9a-f]{16})", stk)
            print(f"CPU#{idx} stack: " + " ".join(vals[:20]), flush=True)
        s.close()
    except OSError as e:
        print("monitor failed:", e, flush=True)
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock)
        s.sendall(b"quit\n")
        s.close()
    except OSError:
        pass
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
    print("DIAG3-DONE dir:", TMP)
    return 0

if __name__ == "__main__":
    sys.exit(main())
