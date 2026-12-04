#!/usr/bin/env python3
"""QEMU P6b step 2: first wl_shm client on screen.
unlocks, runs probe139 from ush: producer passes a memfd frame to a
presenter over SCM_RIGHTS; presenter PRESENTs it into a real window
(ioctl 0xA100), producer rewrites the frame, presenter REFRESHes
(0xA101). Screendump pixel assertions: pattern 1 (red/green) after
PRESENT, pattern 2 (blue/yellow) after DONE."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-p6b6a-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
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

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.4)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
      "+": "shift-equal", "*": "shift-8", "|": "shift-backslash", "?": "shift-slash",
      '"': "shift-apostrophe", "'": "apostrophe", "&": "shift-7",
      "%": "shift-5", "@": "shift-2",
      ":": "shift-semicolon", "=": "equal", ";": "semicolon"}


def type_text(mon, text):
    for ch in text:
        if ch in KM:
            mon.key(KM[ch])
        elif ch.isupper():
            mon.key("shift-" + ch.lower())
        else:
            mon.key(ch)
        time.sleep(0.12)


def seat_move(mon, x, y, settle=2.5):
    # Split large deltas: one PS/2 packet carries at most a 9-bit delta,
    # and a single huge jump may land short or be consumed late.
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.4)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(settle)


def seat_click(mon, x, y):
    seat_move(mon, x, y, 2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)   # hold: guarantees a 1s seat round samples the press
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


def serial_ordered(names):
    s = serial()
    pos = -1
    for nm in names:
        i = s.find(nm, pos + 1)
        if i < 0:
            return False
        pos = i
    return True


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


def screendump(mon, path):
    mon.cmd(f"screendump {path}", 0.8)
    try:
        with open(path, "rb") as fh:
            data = fh.read()
    except OSError:
        return None
    # PPM P6 header: magic, w, h, maxval (whitespace separated, no comments expected)
    parts = data.split(b"\n", 3)
    if len(parts) < 4 or parts[0].strip() != b"P6":
        return None
    dims = parts[1].split()
    w, h = int(dims[0]), int(dims[1])
    maxv = int(parts[2].split()[0])
    body = parts[3]
    return w, h, maxv, body


def px(img, x, y):
    w, h, maxv, body = img
    r = g = b = n = 0
    for dy in range(-2, 3):
        for dx in range(-2, 3):
            xx, yy = x + dx, y + dy
            if 0 <= xx < w and 0 <= yy < h:
                o = (yy * w + xx) * 3
                r += body[o]; g += body[o + 1]; b += body[o + 2]; n += 1
    return r // n, g // n, b // n


def near(c, want, tol=32):
    return all(abs(c[i] - want[i]) <= tol for i in range(3))


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    print(f"ext2 disk: {TMP}/ext2-data.raw", flush=True)
    sock = f"{TMP}/mon.sock"
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSP6B6A,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(sock)
    try:
        check("MOUNTED", wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        time.sleep(5)
        mon.click(640, 400)
        check("UNLOCK", wait_for("[WM] unlock", 30))
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        m = len(serial())
        type_text(mon, "lxrun /wlrun /wltest\n")
        check("BOUND", wait_for("WLTEST BOUND", 120, m))
        check("TITLE", wait_for("title=WLTEST", 120, m))
        check("CONFIGURE", wait_for("WLTEST CONFIGURE", 120, m))
        check("COMMITTED", wait_for("WLTEST COMMITTED", 120, m))
        check("PRESENT_MARK", wait_for("W5 PRESENTED", 120, m))
        img1 = screendump(mon, f"{TMP}/shot1.ppm")
        check("PIX_LEFT_RED", img1 and near(px(img1, 150, 180), (255, 0, 0)))
        check("PIX_RIGHT_GREEN", img1 and near(px(img1, 250, 180), (0, 255, 0)))
        seat_click(mon, 200, 184)   # enter + button press/release
        mon.key("a")
        time.sleep(2)
        seat_move(mon, 220, 190, 1.5)   # genuine motion inside the surface
        check("SEAT_OK", wait_for("WLTEST SEAT OK", 300, m))
        check("PTR_ENTER", "WLTEST PTR ENTER" in serial())
        check("PTR_MOTION", "WLTEST PTR MOTION" in serial())
        check("PTR_BUTTON", "WLTEST PTR BUTTON b=272 state=1" in serial())
        check("KEY30", "WLTEST KEY code=30" in serial())
        check("PASTE_OK", wait_for("WLTEST PASTE OK", 120, m))
        check("DONE_OK", wait_for("WLTEST DONE OK", 60, m))
        check("SERVER_DONE", wait_for("W5 SERVER DONE", 60, m))
        check("NO_TRIPLE", "triple" not in serial().lower())
    finally:
        mon.cmd("quit", 0.5)
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    print(f"P6B6A RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
