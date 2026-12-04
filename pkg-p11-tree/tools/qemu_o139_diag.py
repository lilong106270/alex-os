#!/usr/bin/env python3
"""o139 diagnostic boot (not acceptance): boot the current build with
EHCI + usb-kbd/mouse, wait a fixed 75 s, dump the EHCI/DBG serial
lines, quit. Used to pinpoint where enumeration stalls."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o139diag-",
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
            "-device", "nvme,serial=LONGOSO139D,id=nv0",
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
    time.sleep(240)
    try:
        with open(LOG, "rb") as fh:
            data = fh.read().decode(errors="replace")
        print("=== serial (EHCI/DBG/READY lines) ===")
        for line in data.splitlines():
            if "EHCI" in line or "READY" in line:
                print(line)
        print("=== last 5 lines ===")
        print("\n".join(data.splitlines()[-5:]))
    except OSError as e:
        print("no serial:", e)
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
    print("DIAG-DONE dir:", TMP)
    return 0

if __name__ == "__main__":
    sys.exit(main())
