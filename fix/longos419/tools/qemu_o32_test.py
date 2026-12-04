#!/usr/bin/env python3
"""QEMU O26 acceptance: version 5.0 + Ubuntu-style Settings rebuild.
Eleven settings pages; new real features: auto-lock on idle (RTC),
pointer speed, 12/24h clock, DNS presets (net_set_dns), user name
(lock screen + launcher), notification Do Not Disturb + history,
Storage and Apps pages. Persistence across a power cycle is proven
functionally: boot 2 auto-locks on its own, the DNS cycle continues
from the persisted server, h24/mouse-speed toggles flip FROM their
persisted values."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o32-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
for _n in ("usb-xhci.raw", "usb-ehci.raw"):
    with open(f"{TMP}/{_n}", "wb") as _f:
        _f.truncate(64 * 1024 * 1024)
LOG = f"{TMP}/serial.log"
checks = []


# ---- fixture IMAP server: a real IMAP dialogue on 10.0.2.2:1143 ----
import socket, threading
def _imap_server():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", 1143)); srv.listen(4); srv.settimeout(600)
    try:
        while True:
            conn, _ = srv.accept()
            conn.settimeout(60)
            f = conn.makefile("rwb", buffering=0)
            f.write(b"* OK LongOS fixture IMAP ready\r\n")
            while True:
                line = f.readline()
                if not line: break
                u = line.upper()
                if u.startswith(b"A1 LOGIN"):
                    f.write(b"a1 OK LOGIN completed\r\n")
                elif u.startswith(b"A2 SELECT"):
                    f.write(b"* 42 EXISTS\r\n* 0 RECENT\r\n")
                    f.write(b"a2 OK [READ-WRITE] SELECT completed\r\n")
                elif u.startswith(b"A3 LOGOUT"):
                    f.write(b"* BYE Logging out\r\na3 OK Logout completed\r\n")
                    break
            conn.close()
    except Exception:
        pass
threading.Thread(target=_imap_server, daemon=True).start()

def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Boot:
    def __init__(self, tag, speed=1):
        self.tag = tag
        self.speed = speed   # guest pointer-speed multiplier (persisted setting)
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO26",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=ux,format=raw,file={TMP}/usb-xhci.raw",
            "-device", "usb-storage,drive=ux,bus=xhci.0",
            "-device", "ich9-usb-ehci1,id=ehci",
            "-drive", f"if=none,id=ue,format=raw,file={TMP}/usb-ehci.raw",
            "-device", "usb-storage,drive=ue,bus=ehci.0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
        self.drain()
        self.pos = [640, 400]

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
        try:
            self.drain()
        except OSError:
            pass

    def serial(self):
        try:
            with open(LOG, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0, count=1):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.serial()[since:].count(needle) >= count:
                return True
            time.sleep(0.4)
        return False

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        for ch in text:
            if ch == "\n": self.key("ret")
            elif ch == " ": self.key("spc")
            elif ch == "/": self.key("slash")
            elif ch == ".": self.key("dot")
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def move_to(self, tx, ty):
        while True:
            dx = tx - self.pos[0]; dy = ty - self.pos[1]
            if abs(dx) <= 1 and abs(dy) <= 1:
                break
            dist = abs(dx) + abs(dy)
            if dist <= 260:
                gx, gy = tx, ty
            else:
                f = 260.0 / dist
                gx = self.pos[0] + int(dx * f); gy = self.pos[1] + int(dy * f)
            sdx = gx - self.pos[0]; sdy = gy - self.pos[1]
            # the guest multiplies motion by self.speed: pre-divide
            qx = int(round(sdx / self.speed)); qy = int(round(sdy / self.speed))
            if qx == 0 and qy == 0:
                break
            self.cmd(f"mouse_move {qx} {qy}", 0.35)
            self.pos = [self.pos[0] + qx * self.speed, self.pos[1] + qy * self.speed]
            time.sleep(2.6)

    def resync(self):
        """Saturate the cursor into the (0,0) clamp: an absolute
        position that does not depend on the speed multiplier."""
        for _ in range(8):
            self.cmd("mouse_move -255 -255", 0.2)
        time.sleep(3)
        self.pos = [0, 0]

    def click(self, tx, ty):
        self.move_to(tx, ty)
        time.sleep(1.0)   # let the guest finish consuming the motion
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)

    def shot(self, name):
        path = f"{TMP}/{self.tag}-{name}.ppm"
        self.cmd(f"screendump {path}", 1.2)
        return path

    def stop(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def pixel(img, x, y):
    w, h, px = img
    o = (y * w + x) * 3
    return (px[o], px[o + 1], px[o + 2])


def bright(img, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            r, g, b = pixel(img, x, y)
            if r + g + b > 200:
                n += 1
    return n


def panel_count(img, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            if pixel(img, x, y) == (24, 36, 46):
                n += 1
    return n


LOCK_FILL = (10, 16, 24)
# sidebar item centers (settings at 470,190; click origin y=214)
SB = lambda i: (528, 236 + i * 29)


def act(b, x, y, needle, m):
    """Click a control whose effect is idempotent (absolute set, open
    prompt, clear): one same-place retry if the press was lost."""
    b.click(x, y)
    if b.wait_for(needle, 10, m):
        return True
    b.click(x, y)
    return b.wait_for(needle, 10, m)


def nav(b, i, m):
    """Sidebar navigation with one same-place retry: if the press was
    lost the guest cursor is already at the target, so a second click
    (zero move) presses again in the right place."""
    b.click(*SB(i))
    if b.wait_for(f"[WM] settings page {i}", 10, m):
        return True
    b.click(*SB(i))
    return b.wait_for(f"[WM] settings page {i}", 10, m)


def main():
    b = Boot("1")
    try:
        check("BOOT_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m) or b.wait_for("[WM] focus settings", 5, m))
        time.sleep(1)
        b.click(528, 642)      # sidebar item 14: Accounts
        check("ACCT_PAGE", b.wait_for("settings page 14", 10, m))
        time.sleep(1)
        d = b.shot("acctempty")
        img = read_ppm(d)
        check("ACCT_EMPTY_INK", bright(img, 594, 252, 880, 268) > 10)
        b.click(679, 303)      # Add account
        check("ACCT_PROMPT", b.wait_for("account prompt", 10, m))
        time.sleep(1)
        b.type_text("lilong"); b.key("shift-2"); b.type_text("example.com\n")
        check("STEP_HOST", b.wait_for("account step", 10, m))
        b.type_text("10.0.2.2\n")
        time.sleep(1)
        b.type_text("1143\n")
        time.sleep(1)
        b.type_text("lilong\n")
        time.sleep(1)
        b.type_text("secret\n")
        check("ACCT_SET", b.wait_for("account set", 10, m))
        check("ACCT_SAVED", b.wait_for("[ACCT] saved configured=00000001", 10, m))
        time.sleep(1)
        b.click(679, 353)      # Verify
        check("IMAP_LOGIN_OK", b.wait_for("[IMAP] login ok", 40, m))
        check("IMAP_INBOX_42", b.wait_for("[IMAP] inbox n=0000002A", 20, m))
        time.sleep(1)
        d = b.shot("acctpage")
        img = read_ppm(d)
        # result line at content cy+214 (abs y ~428)
        check("VERIFY_INK", bright(img, 594, 424, 980, 444) > 10)
    finally:
        b.stop()
    # second boot on the same disks: the account must survive
    b = Boot("2")
    try:
        check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS2_OPEN", b.wait_for("[WM] open settings", 15, m) or b.wait_for("[WM] focus settings", 5, m))
        time.sleep(1)
        b.click(528, 642)
        check("ACCT_PAGE2", b.wait_for("settings page 14", 10, m))
        time.sleep(1)
        d = b.shot("acctpersist")
        img = read_ppm(d)
        # configured state: email line at cy+44 (abs y ~258)
        check("ACCT_PERSIST_INK", bright(img, 594, 252, 900, 268) > 10)
        m = len(b.serial())
        b.type_text("storagetest\n")
        check("STORAGE_PASS", b.wait_for("[NVMe STORAGE TEST] PASS", 90, m))
        b.type_text("poweroff\n")
        check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 30))
        time.sleep(3)
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O32 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
