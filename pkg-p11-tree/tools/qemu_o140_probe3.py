#!/usr/bin/env python3
# o140 PRE-FLIGHT PROBE (diagnostic): QEMU topology for UHCI.
# Boots the stock kernel with ONLY ich9-usb-uhci1 and usb-kbd/
# usb-mouse attached to its bus; dumps `info usb` and `info pci`
# from HMP. Guest driver state is irrelevant — this only learns
# the bus name, the devices' negotiated speed on UHCI, and the
# PCI identity (class/prog-if/BAR) the new driver will bind to.
# If bus=uhci1.0 is wrong QEMU exits at once and stderr says so.
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOG_DIR = os.environ["LONGOS_QEMU_LOG_DIR"]
os.makedirs(LOG_DIR, exist_ok=True)
TMP = tempfile.mkdtemp(prefix="longos419-o140probe-", dir=LOG_DIR)
subprocess.run([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                "--out", f"{TMP}/boot.raw"], check=True)
subprocess.run(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"],
               check=True)
LOG = f"{TMP}/serial.log"
hsock = f"{TMP}/mon.sock"

class HMP:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                self.s.connect(path); break
            except OSError:
                time.sleep(0.2)
        self.s.settimeout(5)
        self._prompt()
    def _prompt(self):
        data = b""
        while b"(qemu)" not in data:
            d = self.s.recv(4096)
            if not d: break
            data += d
        return data.decode(errors="replace")
    def cmd(self, c):
        self.s.sendall((c + "\n").encode())
        time.sleep(0.5)
        return self._prompt()
    def close(self):
        self.s.close()

args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
        "-cpu", "max", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-device", os.environ.get("UHCI_DEV", "ich9-usb-uhci1") + ",id=uhci1",
        "-device", "usb-kbd,bus=uhci1.0",
        "-device", "usb-mouse,bus=uhci1.0",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{hsock},server=on,wait=off", "-no-reboot"]
err = open(f"{TMP}/qemu.stderr.log", "wb")
p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=err)
try:
    time.sleep(12)
    if p.poll() is not None:
        print("QEMU EXITED EARLY rc:", p.returncode, flush=True)
    else:
        hmp = HMP(hsock)
        print("=== info usb ===", flush=True)
        print(hmp.cmd("info usb"), flush=True)
        print("=== info pci (usb lines) ===", flush=True)
        out = hmp.cmd("info pci")
        keep = []
        lines = out.splitlines()
        for i, ln in enumerate(lines):
            if "USB" in ln or "usb" in ln:
                keep.extend(lines[max(0, i - 2):i + 4])
        print("\n".join(keep), flush=True)
        hmp.close()
finally:
    p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
err.close()
print("stderr:", open(f"{TMP}/qemu.stderr.log").read()[:500], flush=True)
print("PROBE-DONE dir:", TMP, flush=True)
