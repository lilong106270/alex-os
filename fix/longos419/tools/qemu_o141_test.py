#!/usr/bin/env python3
# o141 acceptance: USB hub + FTDI USB serial on UHCI.
#
# Topology: ich9-usb-uhci1 only. Root port 1 -> usb-hub with a
# usb-kbd on hub port 1 (dotted path port=1.1); root port 2 ->
# usb-serial (FTDI 0403:6001) backed by a TCP chardev the harness
# drives. A usb-mouse is hot-plugged onto hub port 2 mid-run via
# HMP device_add to prove the hub change-interrupt path.
#
# Checks (RESULT: x/14 PASS):
#   1  READY           boot reached the NVMe ready marker
#   2  HUB_ENUM        root port 1 enumerated vid=00000409 (the hub)
#   3  HUB_PORTS       [UHCI] hub ports= printed, value >= 2
#   4  DOWN_ENUM       hub port 1 enumerated vid=00000627 (kbd)
#   5  DOWN_ARM        downstream kbd interrupt armed
#   6  HUB_ARM         hub change endpoint armed
#   7  KEY_VIA_HUB     sendkey a -> [UHCI-IN] K total >= 2
#   8  SER_ENUM        root port 2 enumerated vid=00000403 (FTDI)
#   9  SER_READY       [SER] ftdi ready
#  10  SER_OUT         chardev socket received HELLO-HOST
#  11  SER_IN          socket sent PING141 -> [SER] rx PING141
#  12  HOTPLUG         device_add mouse on hub port 2 -> enumerated
#  13  MOUSE_VIA_HUB   mouse_move -> [UHCI-IN] M total >= 1
#  14  NO_ERROR        no intr error / enum failure / ftdi failure
import os, re, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o141-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
SER_PORT = 18741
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

def uin_total(s, kind):
    best = 0
    for m in re.finditer(r"\[UHCI-IN\] total=([0-9A-Fa-f]+) port=[0-9A-Fa-f]+ ([KMH]) ", s):
        if m.group(2) == kind:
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

class SerSock:
    """Client of the QEMU chardev server socket; reader thread."""
    def __init__(self, port):
        self.buf = bytearray()
        self.sock = None
        for _ in range(150):
            try:
                self.sock = socket.create_connection(("127.0.0.1", port),
                                                     timeout=5)
                break
            except OSError:
                time.sleep(0.2)
        if self.sock is None:
            raise RuntimeError("cannot connect to chardev socket")
        self.sock.settimeout(1)
        self.alive = True
        threading.Thread(target=self._read, daemon=True).start()
    def _read(self):
        while self.alive:
            try:
                d = self.sock.recv(4096)
                if d:
                    self.buf += d
            except OSError:
                time.sleep(0.1)
    def text(self):
        return bytes(self.buf).decode(errors="replace")
    def send(self, data):
        self.sock.sendall(data.encode())
    def close(self):
        self.alive = False
        try:
            self.sock.close()
        except OSError:
            pass

def main():
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"])
    r = subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                        "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    if r.returncode != 0:
        print("RESULT: 0/14 PASS (disk build failed)", flush=True)
        return 1
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    sock = f"{TMP}/mon.sock"
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSO141,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "ich9-usb-uhci1,id=uhci1",
            "-device", "usb-hub,bus=uhci1.0,port=1",
            "-device", "usb-kbd,bus=uhci1.0,port=1.1",
            "-chardev", f"socket,host=127.0.0.1,port={SER_PORT},server=on,wait=off,id=ser0",
            "-device", "usb-serial,bus=uhci1.0,port=2,chardev=ser0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
    ser = None
    try:
        ser = SerSock(SER_PORT)
        t0 = time.time()
        ready = False
        while time.time() - t0 < 480:
            if "[NVMe STORAGE] READY" in serial():
                ready = True
                break
            time.sleep(0.5)
        check("READY", ready)
        time.sleep(3)
        s = serial()
        check("HUB_ENUM", "[UHCI] port 00000001: enumerated vid=00000409" in s)
        m = re.search(r"\[UHCI\] hub ports=([0-9A-Fa-f]+)", s)
        check("HUB_PORTS", bool(m) and int(m.group(1), 16) >= 2)
        check("DOWN_ENUM", "[UHCI] hub port 00000001: enumerated vid=00000627" in s)
        check("DOWN_ARM", "intr armed port=00000001 ep=00000081" in s and " kbd" in s)
        check("HUB_ARM", re.search(r"intr armed port=[0-9A-Fa-f]+ ep=[0-9A-Fa-f]+ ls=[0-9A-Fa-f]+ hub", s) is not None)
        check("SER_ENUM", "[UHCI] port 00000002: enumerated vid=00000403" in s)
        check("SER_READY", "[SER] ftdi ready" in s)

        hmp = HMP(sock)
        hmp.cmd("sendkey a")
        time.sleep(2)
        check("KEY_VIA_HUB", uin_total(serial(), "K") >= 2)

        t0 = time.time()
        out_ok = False
        while time.time() - t0 < 20:
            if "HELLO-HOST" in ser.text():
                out_ok = True
                break
            time.sleep(0.3)
        check("SER_OUT", out_ok)
        ser.send("PING141\n")
        t0 = time.time()
        in_ok = False
        while time.time() - t0 < 20:
            if "[SER] rx PING141" in serial():
                in_ok = True
                break
            time.sleep(0.3)
        check("SER_IN", in_ok)

        hmp.cmd("device_add usb-mouse,bus=uhci1.0,port=1.2")
        t0 = time.time()
        hp_ok = False
        while time.time() - t0 < 60:
            s = serial()
            if "[UHCI] hub port 00000002: enumerated vid=00000627" in s:
                hp_ok = True
                break
            time.sleep(0.5)
        check("HOTPLUG", hp_ok)
        if hp_ok:
            out = hmp.query("info mice")
            for ln in out.splitlines():
                if "HID" in ln and "#" in ln:
                    try:
                        hmp.cmd("mouse_set "
                                + ln.split("#")[1].split(":")[0].strip())
                    except (ValueError, IndexError):
                        pass
            hmp.cmd("mouse_move 10 5")
            time.sleep(2)
        check("MOUSE_VIA_HUB", uin_total(serial(), "M") >= 1)
        s = serial()
        check("NO_ERROR", "[UHCI] intr error" not in s
              and "enum:" not in s
              and "no bulk eps" not in s
              and "reset but not enabled" not in s)
        hmp.close()
    finally:
        if ser:
            ser.close()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    npass = sum(1 for _, ok in CHECKS if ok)
    print(f"RESULT: {npass}/14 PASS", flush=True)
    print("LOGS:", TMP, flush=True)
    return 0 if npass == 14 else 1

if __name__ == "__main__":
    sys.exit(main())
