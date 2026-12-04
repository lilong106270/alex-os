#!/usr/bin/env python3
# o139 DIAGNOSTIC 8 (not an acceptance harness): dump the actual QH /
# qTD memory in the failing (original) composition after injecting
# both keyboard and mouse events. Settles guest-link vs QEMU-side.
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOG_DIR = os.environ["LONGOS_QEMU_LOG_DIR"]
os.makedirs(LOG_DIR, exist_ok=True)
TMP = tempfile.mkdtemp(prefix="longos419-o139diag8-", dir=LOG_DIR)
subprocess.run([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                "--out", f"{TMP}/boot.raw"], check=True)
subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"],
               check=True)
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

def serial():
    try:
        return open(LOG, "rb").read().decode(errors="replace")
    except OSError:
        return ""

def kind_max(kind):
    mx = 0
    for ln in serial().splitlines():
        if "[EHCI-IN]" in ln and f" {kind} " in ln:
            try:
                mx = max(mx, int(ln.split("total=")[1].split()[0], 16))
            except (ValueError, IndexError):
                pass
    return mx

def xp(hmp, addr, n):
    out = hmp.cmd(f"xp /{n}wx 0x{addr:x}")
    # HMP xp prints bare-hex addresses ("0000000014cb2700: 0x........");
    # keep the value words after the colon of each result line.
    words = []
    for ln in out.splitlines():
        if ":" in ln and "0x" in ln:
            tail = ln.split(":", 1)[1]
            words += re.findall(r"0x[0-9a-fA-F]+", tail)
    return " ".join(words[:n]) if words else ("RAW: " + out[-300:])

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
        "-monitor", f"unix:{hsock},server=on,wait=off", "-no-reboot"]
p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                     stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
try:
    t0 = time.time()
    while time.time() - t0 < 480:
        if "[NVMe STORAGE] READY" in serial():
            break
        time.sleep(0.5)
    print("READY-WAIT:", round(time.time() - t0, 1), "s", flush=True)
    time.sleep(3)
    addrs = []
    for ln in serial().splitlines():
        if "[EHCI-DBG] qh=" in ln:
            m = re.search(r"qh=([0-9A-F]+) qtd=([0-9A-F]+) head=([0-9A-F]+)"
                          r" tail=([0-9A-F]+) link0=([0-9A-F]+)", ln)
            if m:
                addrs.append(tuple(int(x, 16) for x in m.groups()))
                print("ARM-DUMP:", ln.strip(), flush=True)
    hmp = HMP(hsock)
    hmp.cmd("sendkey a")
    time.sleep(4)
    print("K after sendkey:", kind_max("K"), flush=True)
    out = hmp.cmd("info mice")
    hid_idx = None
    for ln in out.splitlines():
        if "HID" in ln and "#" in ln:
            try:
                hid_idx = int(ln.split("#")[1].split(":")[0])
            except (ValueError, IndexError):
                pass
    if hid_idx is not None:
        hmp.cmd(f"mouse_set {hid_idx}")
    hmp.cmd("mouse_move 30 30")
    time.sleep(2)
    hmp.cmd("mouse_button 1")
    time.sleep(1)
    hmp.cmd("mouse_button 0")
    time.sleep(4)
    print("M after mouse events:", kind_max("M"), flush=True)
    if len(addrs) >= 2:
        (qh0, qtd0, _, _, _), (qh1, qtd1, _, _, _) = addrs[0], addrs[1]
        print(f"QH0 @{qh0:08x}:", xp(hmp, qh0, 12), flush=True)
        print(f"QH1 @{qh1:08x}:", xp(hmp, qh1, 12), flush=True)
        print(f"QTD0 @{qtd0:08x}:", xp(hmp, qtd0, 8), flush=True)
        print(f"QTD1 @{qtd1:08x}:", xp(hmp, qtd1, 8), flush=True)
    hmp.close()
finally:
    p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
print("DIAG8-DONE dir:", TMP, flush=True)
