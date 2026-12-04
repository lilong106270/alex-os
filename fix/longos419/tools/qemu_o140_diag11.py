#!/usr/bin/env python3
# o140 DIAGNOSTIC 11 (not an acceptance harness): UHCI trace capture.
# Same composition as the o140 harness (uhci1 only, explicit ports).
# Packet-level trace events only (rare -> whole-boot capture is
# small): queue_add/del, packet_add/link/unlink/cancel/complete.
# Answers: were the interrupt TDs ever submitted (packet_add with
# the interrupt tokens), and do completions fire after injection?
# Expected tokens: kbd 0xE08269 (addr2 ep1 mp8), mouse 0x608369
# (addr3 ep1 mp4).
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOG_DIR = os.environ["LONGOS_QEMU_LOG_DIR"]
os.makedirs(LOG_DIR, exist_ok=True)
TMP = tempfile.mkdtemp(prefix="longos419-o140diag11-", dir=LOG_DIR)
subprocess.run([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                "--out", f"{TMP}/boot.raw"], check=True)
subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"],
               check=True)
subprocess.run(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"],
               check=True)
LOG = f"{TMP}/serial.log"
TRACE = f"{TMP}/trace.log"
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
        time.sleep(0.4)
        return self._prompt()
    def close(self):
        self.s.close()

def serial():
    try:
        return open(LOG, "rb").read().decode(errors="replace")
    except OSError:
        return ""

# NOTE: usb_uhci_packet_link_async / _unlink_async / _cancel POISON
# the whole -trace list in this QEMU build (empirically: enabling any
# of them yields a zero-byte trace file, queue_add included). They
# are excluded here.
EVENTS = ",".join("enable=" + e for e in [
    "usb_uhci_queue_add", "usb_uhci_queue_del",
    "usb_uhci_packet_add", "usb_uhci_packet_del",
    "usb_uhci_packet_complete_success", "usb_uhci_packet_complete_shortxfer",
    "usb_uhci_packet_complete_stall", "usb_uhci_packet_complete_error",
    "usb_uhci_packet_complete_babble", "usb_uhci_td_complete"])
args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
        "-cpu", "max", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO140,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-kbd,bus=uhci1.0,port=1",
        "-device", "usb-mouse,bus=uhci1.0,port=2",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{hsock},server=on,wait=off",
        "-trace", EVENTS, "-D", TRACE, "-no-reboot"]
p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                     stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
try:
    t0 = time.time()
    while time.time() - t0 < 480:
        if "[NVMe STORAGE] READY" in serial():
            break
        time.sleep(0.5)
    print("READY-WAIT:", round(time.time() - t0, 1), "s", flush=True)
    time.sleep(2)
    hmp = HMP(hsock)
    out = hmp.cmd("info mice")
    for ln in out.splitlines():
        if "HID" in ln and "#" in ln:
            try:
                hmp.cmd("mouse_set " + ln.split("#")[1].split(":")[0].strip())
            except (ValueError, IndexError):
                pass
    hmp.cmd("sendkey a")
    time.sleep(3)
    hmp.cmd("mouse_move 10 5")
    time.sleep(3)
    hmp.cmd("mouse_button 1")
    time.sleep(1)
    hmp.cmd("mouse_button 0")
    time.sleep(3)
    print("UHCI-IN lines:", serial().count("[UHCI-IN]"), flush=True)
    hmp.cmd("quit")          # clean exit flushes the trace stdio buffer
    hmp.close()
finally:
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        pass
    if p.poll() is None:
        p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
time.sleep(1)
txt = ""
if os.path.exists(TRACE):
    txt = open(TRACE, "rb").read().decode(errors="replace")
lines = txt.splitlines()
print("TRACE lines:", len(lines), flush=True)
for tok in ["e08269", "608369"]:
    hits = [ln for ln in lines if tok in ln.lower()]
    print(f"token {tok}: {len(hits)} lines", flush=True)
    for ln in hits[:12]:
        print("  ", ln[:180], flush=True)
comp = [ln for ln in lines if "complete" in ln]
print("completions (all):", len(comp), flush=True)
for ln in comp[:12]:
    print("  ", ln[:180], flush=True)
dels = [ln for ln in lines if "queue_del" in ln or "cancel" in ln]
print("queue_del/cancel:", len(dels), flush=True)
for ln in dels[:8]:
    print("  ", ln[:180], flush=True)
print("DIAG11-DONE dir:", TMP, flush=True)
