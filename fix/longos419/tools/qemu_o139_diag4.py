#!/usr/bin/env python3
# o139 DIAGNOSTIC (not an acceptance harness): which mouse does HMP
# feed in the o139 composition? Boots the same EHCI machine, waits
# for the mouse to arm, then tries mouse_move before/after
# `mouse_set` and reports [EHCI-IN] M-line counts + `info mice`.
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOG_DIR = os.environ["LONGOS_QEMU_LOG_DIR"]
os.makedirs(LOG_DIR, exist_ok=True)
TMP = tempfile.mkdtemp(prefix="longos419-o139diag4-", dir=LOG_DIR)
subprocess.run([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                "--out", f"{TMP}/boot.raw"], check=True)
subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"],
               check=True)
LOG = f"{TMP}/serial.log"
sock = f"{TMP}/mon.sock"

class HMP:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                self.s.connect(path); break
            except OSError:
                time.sleep(0.2)
        self.s.settimeout(5)
        self.buf = b""
        self._read_until_prompt()
    def _read_until_prompt(self):
        while b"(qemu)" not in self.buf:
            d = self.s.recv(4096)
            if not d: break
            self.buf += d
        out, self.buf = self.buf, b""
        return out.decode(errors="replace")
    def cmd(self, c):
        self.s.sendall((c + "\n").encode())
        time.sleep(0.4)
        return self._read_until_prompt()
    def close(self):
        self.s.close()

def serial():
    try:
        return open(LOG, "rb").read().decode(errors="replace")
    except OSError:
        return ""

def m_count():
    return sum(1 for ln in serial().splitlines()
               if "[EHCI-IN]" in ln and " M " in ln)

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
subprocess.run(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"], check=True)
p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                     stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
try:
    t0 = time.time()
    while time.time() - t0 < 480:
        if "intr armed port=00000002" in serial():
            break
        time.sleep(0.5)
    print("ARMED-WAIT:", round(time.time() - t0, 1), "s", flush=True)
    hmp = HMP(sock)
    print("INFO MICE:\n", hmp.cmd("info mice"), flush=True)
    hmp.cmd("mouse_move 30 30")
    time.sleep(3)
    print("M after plain move:", m_count(), flush=True)
    out = hmp.cmd("info mice")
    usb_idx = None
    for ln in out.splitlines():
        if "HID" in ln and "#" in ln:
            try:
                usb_idx = int(ln.split("#")[1].split(":")[0])
            except (ValueError, IndexError):
                pass
    print("USB mouse idx:", usb_idx, flush=True)
    if usb_idx is not None:
        print(hmp.cmd(f"mouse_set {usb_idx}"), flush=True)
        hmp.cmd("mouse_move 30 30")
        time.sleep(3)
        print("M after mouse_set+move:", m_count(), flush=True)
        hmp.cmd("mouse_button 1")
        time.sleep(1)
        hmp.cmd("mouse_button 0")
        time.sleep(3)
        print("M after button:", m_count(), flush=True)
    hmp.close()
finally:
    p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
print("DIAG4-DONE dir:", TMP, flush=True)
