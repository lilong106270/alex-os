/* DIAGNOSTIC VARIANT of qemu_o138_test.py (no virtio-tablet): proves the EV_REL channel end-to-end. NOT the acceptance test. */
#!/usr/bin/env python3
"""o138 acceptance: virtio-input (keyboard/mouse/tablet, modern 0x1052).

NOTE: this filename was previously an unrelated o109-isolation probe
(p138 mmap cycle); the number is reclaimed for the P8 virtio-input
step, like o137 reclaimed its file before it.

Boots with -device virtio-keyboard-pci / virtio-mouse-pci /
VNC (RFB) client: QMP input-send-event with a device argument ABORTS
QEMU 8.2.2 for virtio-input devices (host bug: object_property_find
for 'qemu-fixed-text-console.device'; device-targeted sends crash,
broadcast works, no display property value helps — see
o138-inventory.md), and broadcast also feeds PS/2, so it cannot
isolate the virtio path. VNC pointer/key events go through the display
console, the intended host path for virtio-input. A temporary
[VINPUT] per-event trace in the driver proves the events arrived via
virtio-input specifically (removed before close; the clean build is
re-run on behavior alone).

Checks (12): READY, INPUT_KBD, INPUT_MOUSE, INPUT_TAB, VMOUSE_UNLOCK,
VKEY_TYPE (GHELLO STARTED+SHOWN), VMOUSE_CLICK, VKEY_APP, DONE_OK,
VKEY_EV ([VINPUT] EV_KEY seen), VREL_EV (EV_REL seen), VABS_EV (EV_ABS
seen) -> O138 RESULT: x/12.
"""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o138-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial()[since:]:
            return True
        time.sleep(0.4)
    return False


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.drain()

    def drain(self):
        self.s.settimeout(0.2)
        try:
            while True:
                if not self.s.recv(65536):
                    break
        except OSError:
            pass

    def cmd(self, c, wait=0.15):
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return
        time.sleep(wait)
        self.drain()


class Vnc:
    """Minimal RFB 3.8 client: handshake, then KeyEvent/PointerEvent.
    Never requests framebuffer updates, so the server sends nothing
    unsolicited; coordinates are guest framebuffer pixels."""
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.s.settimeout(5)
        ver = self._read(12)
        assert ver.startswith(b"RFB 003."), ver
        self.s.sendall(b"RFB 003.008\n")
        n = self._read(1)[0]
        types = self._read(n)
        assert 1 in types, types
        self.s.sendall(bytes([1]))  # None
        res = self._read(4)
        assert int.from_bytes(res, "big") == 0, res
        self.s.sendall(bytes([1]))  # shared
        self.w = int.from_bytes(self._read(2), "big")
        self.h = int.from_bytes(self._read(2), "big")
        self._read(16)  # pixel format
        nl = int.from_bytes(self._read(4), "big")
        self._read(nl)  # desktop name
        self.pos = (self.w // 2, self.h // 2)

    def _read(self, n):
        data = b""
        while len(data) < n:
            chunk = self.s.recv(n - len(data))
            if not chunk:
                raise RuntimeError("vnc closed")
            data += chunk
        return data

    def _drain(self):
        self.s.settimeout(0.05)
        try:
            while self.s.recv(65536):
                pass
        except OSError:
            pass
        self.s.settimeout(5)

    def key(self, keysym, hold=0.05):
        self.s.sendall(bytes([4, 1, 0, 0]) + keysym.to_bytes(4, "big"))
        time.sleep(hold)
        self.s.sendall(bytes([4, 0, 0, 0]) + keysym.to_bytes(4, "big"))
        time.sleep(0.12)
        self._drain()

    def type_text(self, text):
        special = {"\n": 0xFF0D, " ": 0x20, "/": 0x2F, ".": 0x2E, "-": 0x2D,
                   "_": None, "=": 0x3D, ";": 0x3B, ":": None, "'": 0x27,
                   ",": 0x2C}
        for ch in text:
            if ch == "_":
                self.s.sendall(bytes([4, 1, 0, 0]) + (0xFFE1).to_bytes(4, "big"))
                self.key(0x2D)
                self.s.sendall(bytes([4, 0, 0, 0]) + (0xFFE1).to_bytes(4, "big"))
                time.sleep(0.12)
                continue
            if ch == ":":
                self.s.sendall(bytes([4, 1, 0, 0]) + (0xFFE1).to_bytes(4, "big"))
                self.key(0x3B)
                self.s.sendall(bytes([4, 0, 0, 0]) + (0xFFE1).to_bytes(4, "big"))
                time.sleep(0.12)
                continue
            if ch in special:
                self.key(special[ch])
            elif ch.isupper():
                self.s.sendall(bytes([4, 1, 0, 0]) + (0xFFE1).to_bytes(4, "big"))
                self.key(ord(ch.lower()))
                self.s.sendall(bytes([4, 0, 0, 0]) + (0xFFE1).to_bytes(4, "big"))
                time.sleep(0.12)
            else:
                self.key(ord(ch))

    def pointer(self, x, y, buttons):
        self.s.sendall(bytes([5, buttons]) + x.to_bytes(2, "big") + y.to_bytes(2, "big"))

    def move_to(self, x, y, settle=2.5):
        self.pointer(x, y, 0)
        self.pos = (x, y)
        time.sleep(settle)
        self._drain()

    def click(self, x, y, hold=1.0):
        self.move_to(x, y)
        self.pointer(x, y, 1)
        time.sleep(hold)
        self.pointer(x, y, 0)
        time.sleep(0.5)
        self._drain()


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    sock = f"{TMP}/mon.sock"
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSO138,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "virtio-keyboard-pci,id=vkb0",
            "-device", "virtio-mouse-pci,id=vms0",
            "-display", f"vnc=unix:{TMP}/vnc.sock",
            "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(sock)
    vnc = Vnc(f"{TMP}/vnc.sock")
    try:
        check("READY", wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        s = serial()
        check("INPUT_KBD", "[INPUT] virtio QEMU Virtio Keyboard" in s)
        check("INPUT_MOUSE", "[INPUT] virtio QEMU Virtio Mouse" in s)
        check("INPUT_TAB", "[INPUT] virtio QEMU Virtio Tablet" in s)
        time.sleep(5)
        # VNC pointer click unlocks (cursor already at center 640,400)
        vnc.click(640, 400)
        check("VMOUSE_UNLOCK", wait_for("[WM] unlock", 30))
        time.sleep(2.5)
        # VNC pointer: focus the Terminal, then VNC keys type the command
        vnc.click(400, 500)
        time.sleep(1.5)
        m = len(serial())
        vnc.type_text("lxrun /wlrun /gtkhello\n")
        check("VKEY_TYPE", wait_for("GHELLO STARTED", 180, m) and wait_for("GHELLO SHOWN", 120, m))
        time.sleep(2)
        # VNC pointer: click GHELLO's button at (260,224)
        vnc.click(260, 224)
        check("VMOUSE_CLICK", wait_for("GHELLO CLICKED", 120, m))
        # VNC key to the focused GHELLO window
        vnc.key(ord("a"))
        check("VKEY_APP", wait_for("GHELLO KEY", 120, m))
        check("DONE_OK", wait_for("GHELLO DONE OK", 60, m))
        # Device-specific proof: the [VINPUT] trace shows each event type
        # arriving through virtio-input (behavior alone cannot isolate it,
        # VNC also feeds PS/2).
        s = serial()
        check("VKEY_EV", "[VINPUT] t=00000001" in s)
        check("VREL_EV", "[VINPUT] t=00000002" in s)
        check("VABS_EV", "[VINPUT] t=00000003" in s)
    finally:
        mon.cmd("quit", 0.5)
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    print(f"O138 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
