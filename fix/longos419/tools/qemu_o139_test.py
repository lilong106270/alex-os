#!/usr/bin/env python3
"""o139 acceptance: EHCI HID interrupt transfers (HS kbd/mouse on ehci.0).

Boots with ich9-usb-ehci1 + UHCI companions + usb-kbd/usb-mouse, then
drives input through the HMP monitor (sendkey/mouse_move/mouse_button).
QEMU's input core dispatches HMP keys to BOTH the PS/2 and the USB HID
keyboards, so shell echo will show doubled characters - that is a
harness artifact, not a product bug (real hardware has one keyboard).
Isolation therefore rests on the driver-side [EHCI-IN] counts, not on
what the shell echoes.

Checks (12):
  1  READY                 boot reached the NVMe ready marker
  2  EHCI_OK               [EHCI] controller ok ports=6
  3  ENUM_KBD              port 1 HS enumerated vid 0627
  4  ENUM_MOUSE            port 2 HS enumerated vid 0627
  5  ARM_KBD               interrupt QH armed, port 1, kbd
  6  ARM_MOUSE             interrupt QH armed, port 2, mouse
  7  KEY_A                 sendkey a -> [EHCI-IN] K total >= 2
  8  KEY_B                 sendkey b -> [EHCI-IN] K total >= 4
  9  MOUSE_MOVE            mouse_move -> [EHCI-IN] M total >= 1
 10  MOUSE_BTN             mouse_button press/release -> M total >= 2
 11  NO_HALT               no "[EHCI] intr halted" lines
 12  IDLE_QUIET            [EHCI-IN] count stable across 3 s idle
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o139-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
CHECKS = []

def check(name, ok):
    CHECKS.append((name, ok))
    print(f"[{'PASS' if ok else 'FAIL'}] {name}", flush=True)

def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode(errors="replace")
    except OSError:
        return ""

def ein_total(s, kind=None):
    """Highest total= value among [EHCI-IN] lines, optionally filtered."""
    best = 0
    for m in re.finditer(r"\[EHCI-IN\] total=([0-9A-Fa-f]+) port=[0-9A-Fa-f]+ ([KM]) ", s):
        if kind and m.group(2) != kind:
            continue
        best = max(best, int(m.group(1), 16))
    return best

class HMP:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(50):
            try:
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.2)
        else:
            raise RuntimeError("cannot connect to monitor")
        self.s.settimeout(2)
        self._drain()
    def _drain(self):
        try:
            while self.s.recv(65536):
                pass
        except OSError:
            pass
    def cmd(self, line):
        self.s.sendall(line.encode() + b"\n")
        time.sleep(0.4)
        self._drain()
    def query(self, line):
        self.s.sendall(line.encode() + b"\n")
        data = b""
        try:
            while b"(qemu)" not in data:
                d = self.s.recv(65536)
                if not d:
                    break
                data += d
        except OSError:
            pass
        return data.decode(errors="replace")
    def close(self):
        try:
            self.s.sendall(b"quit\n")
        except OSError:
            pass
        self.s.close()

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
    try:
        t0 = time.time()
        ready = False
        while time.time() - t0 < 480:  # o139: 240 s was too tight on the
            # contention-capped TCG host (measured: settle(60) alone ~90 s,
            # port-1 enumeration lands ~115 s; cf. o139 diag2 timings)
            if "[NVMe STORAGE] READY" in serial():
                ready = True
                break
            time.sleep(0.5)
        check("READY", ready)
        time.sleep(3)
        s = serial()
        check("EHCI_OK", "[EHCI] controller ok ports=00000006" in s)
        check("ENUM_KBD", "[EHCI] port 00000001: enumerated vid=00000627" in s)
        check("ENUM_MOUSE", "[EHCI] port 00000002: enumerated vid=00000627" in s)
        check("ARM_KBD", "intr armed port=00000001 ep=00000081 eps=00000002 kbd" in s)
        check("ARM_MOUSE", "intr armed port=00000002 ep=00000081 eps=00000002 mouse" in s)

        hmp = HMP(sock)
        # HMP mouse defaults to the PS/2 mouse; select the USB HID
        # mouse so move/button reach the EHCI interrupt endpoint.
        out = hmp.query("info mice")
        for ln in out.splitlines():
            if "HID" in ln and "#" in ln:
                try:
                    hmp.cmd("mouse_set "
                            + ln.split("#")[1].split(":")[0].strip())
                except (ValueError, IndexError):
                    pass
        hmp.cmd("sendkey a")
        time.sleep(1.5)
        check("KEY_A", ein_total(serial(), "K") >= 2)
        hmp.cmd("sendkey b")
        time.sleep(1.5)
        check("KEY_B", ein_total(serial(), "K") >= 4)
        hmp.cmd("mouse_move 10 5")
        time.sleep(1.5)
        check("MOUSE_MOVE", ein_total(serial(), "M") >= 1)
        hmp.cmd("mouse_button 1")
        time.sleep(0.8)
        hmp.cmd("mouse_button 0")
        time.sleep(1.5)
        check("MOUSE_BTN", ein_total(serial(), "M") >= 2)
        s = serial()
        check("NO_HALT", "[EHCI] intr halted" not in s)
        n1 = s.count("[EHCI-IN]")
        time.sleep(3)
        n2 = serial().count("[EHCI-IN]")
        check("IDLE_QUIET", n1 == n2)
        hmp.close()
    finally:
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    n = sum(1 for _, ok in CHECKS if ok)
    print(f"RESULT: {n}/{len(CHECKS)} PASS")
    print("LOGS:", TMP)
    return 0 if n == len(CHECKS) else 1

if __name__ == "__main__":
    sys.exit(main())
