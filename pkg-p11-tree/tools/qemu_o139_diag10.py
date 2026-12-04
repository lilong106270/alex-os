#!/usr/bin/env python3
# o139 DIAGNOSTIC 10 (not an acceptance harness): QEMU trace capture.
# Boots the ORIGINAL composition (chain-linked QHs — requires the
# non-fanout build), waits for READY, then enables EHCI trace events
# at runtime via QMP for a short window covering a keypress and a
# mouse move, and dumps the trace. Answers: does QH1's queue get
# allocated / reset / freed, do guest-bug traces fire, do packets
# get allocated for the mouse queue.
import json, os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOG_DIR = os.environ["LONGOS_QEMU_LOG_DIR"]
os.makedirs(LOG_DIR, exist_ok=True)
TMP = tempfile.mkdtemp(prefix="longos419-o139diag10-", dir=LOG_DIR)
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
qsock = f"{TMP}/qmp.sock"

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

class QMP:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                self.s.connect(path); break
            except OSError:
                time.sleep(0.2)
        self.s.settimeout(10)
        self.buf = b""
        self.line()
        self.execute("qmp_capabilities")
    def line(self):
        while b"\n" not in self.buf:
            d = self.s.recv(4096)
            if not d: raise ConnectionError("eof")
            self.buf += d
        out, self.buf = self.buf.split(b"\n", 1)
        return out.decode(errors="replace")
    def execute(self, cmd, args=None):
        msg = {"execute": cmd}
        if args is not None:
            msg["arguments"] = args
        self.s.sendall((json.dumps(msg) + "\n").encode())
        while True:
            obj = json.loads(self.line())
            if "return" in obj or "error" in obj:
                return obj
    def trace(self, name, on):
        return self.execute("trace-event-set-state",
                            {"name": name, "enable": on})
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
        "-monitor", f"unix:{hsock},server=on,wait=off",
        "-qmp", f"unix:{qsock},server=on,wait=off",
        "-trace", "enable=usb_ehci_guest_bug,"
                  "enable=usb_ehci_queue_action,"
                  "enable=usb_ehci_packet_action,"
                  "enable=usb_ehci_qh_fields",
        "-D", TRACE, "-no-reboot"]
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
    qmp = QMP(qsock)
    # tracing was enabled from launch; the boot flood went to the
    # trace file already — snapshot its size, then only the window
    # after this offset is analysed.
    off0 = os.path.getsize(TRACE) if os.path.exists(TRACE) else 0
    print("TRACE offset at window start:", off0, flush=True)
    hmp = HMP(hsock)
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
    hmp.cmd("sendkey a")
    time.sleep(2)
    hmp.cmd("mouse_move 30 30")
    time.sleep(2)
    hmp.cmd("mouse_button 1")
    time.sleep(1)
    hmp.cmd("mouse_button 0")
    time.sleep(4)
    print("K:", kind_max("K"), "M:", kind_max("M"), flush=True)
    for ev in ["usb_ehci_guest_bug", "usb_ehci_queue_action",
               "usb_ehci_packet_action", "usb_ehci_qh_fields"]:
        qmp.trace(ev, False)
    qmp.close()
    hmp.close()
    time.sleep(1)
    data = b""
    if os.path.exists(TRACE):
        with open(TRACE, "rb") as f:
            f.seek(off0)
            data = f.read()
    txt = data.decode(errors="replace")
    lines = txt.splitlines()
    print(f"TRACE window lines: {len(lines)}", flush=True)
    from collections import Counter
    c = Counter()
    for ln in lines:
        parts = ln.split()
        if len(parts) >= 2:
            c[parts[1]] += 1
    print("TRACE event counts:", dict(c), flush=True)
    bugs = [ln for ln in lines if "guest_bug" in ln]
    print("GUEST BUGS:", len(bugs), flush=True)
    for ln in bugs[:10]:
        print("  ", ln[:200], flush=True)
    qa = [ln for ln in lines if "queue_action" in ln]
    print("QUEUE ACTIONS:", len(qa), flush=True)
    for ln in qa[:20]:
        print("  ", ln[:200], flush=True)
    with open(f"{TMP}/trace-window.txt", "w") as f:
        f.write(txt)
    print("trace window saved", flush=True)
finally:
    p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
print("DIAG10-DONE dir:", TMP, flush=True)
