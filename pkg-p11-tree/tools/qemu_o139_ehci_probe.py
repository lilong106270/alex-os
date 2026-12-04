#!/usr/bin/env python3
"""o139 pre-implementation probe (DIAGNOSTIC, not acceptance).

Boots the CURRENT build with ich9-usb-ehci1 + UHCI companions +
usb-kbd/usb-mouse on ehci.0 and checks, before any o139 code lands:
  1. `info usb`: do the FS HID devices attach to the ehci.0 bus?
  2. serial [EHCI] lines: after the guest writes CONFIGFLAG=1, are
     the FS ports visible (CCS set, PE clear -> "not enabled (FS/LS?)")?
     If the driver never sees them, the harness composition is wrong.
Prints the verdict lines and exits; QEMU is killed, disks are left
in the run dir under LONGOS_QEMU_LOG_DIR (cleaned by hand later).
"""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o139probe-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"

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
            "-device", "nvme,serial=LONGOSO139,id=nv0",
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
    ready = False
    while time.time() - t0 < 240:
        try:
            with open(LOG, "rb") as fh:
                if b"[NVMe STORAGE] READY" in fh.read():
                    ready = True
                    break
        except OSError:
            pass
        time.sleep(0.5)
    print("READY:", ready, flush=True)
    time.sleep(10)
    info = ""
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock)
        s.settimeout(3)
        s.recv(65536)
        s.sendall(b"info usb\n")
        time.sleep(0.5)
        try:
            while True:
                d = s.recv(65536)
                if not d or b"(qemu)" in d:
                    info += d.decode(errors="replace")
                    break
                info += d.decode(errors="replace")
        except OSError:
            pass
        s.sendall(b"quit\n")
        time.sleep(0.5)
    except Exception as e:
        info = f"monitor error: {e}"
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
    print("=== info usb ===")
    print(info)
    print("=== [EHCI] serial lines ===")
    try:
        with open(LOG, "rb") as fh:
            for line in fh.read().decode(errors="replace").splitlines():
                if "[EHCI]" in line:
                    print(line)
    except OSError as e:
        print("no serial:", e)
    print("PROBE-DONE dir:", TMP)
    return 0

if __name__ == "__main__":
    sys.exit(main())
