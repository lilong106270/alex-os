#!/usr/bin/env python3
"""QEMU O26 acceptance: version 5.0 + Ubuntu-style Settings rebuild.
Twelve settings pages (Sound inserted at 3 in O28); new real features: auto-lock on idle (RTC),
pointer speed, 12/24h clock, DNS presets (net_set_dns), user name
(lock screen + launcher), notification Do Not Disturb + history,
Storage and Apps pages. Persistence across a power cycle is proven
functionally: boot 2 auto-locks on its own, the DNS cycle continues
from the persisted server, h24/mouse-speed toggles flip FROM their
persisted values."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o26-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []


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
        check("UNLOCK", b.wait_for("[WM] unlock", 15, m))
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        m = len(b.serial())
        check("ABOUT_PAGE", nav(b, 11, m))
        d = b.shot("about")
        check("ABOUT_INK", bright(read_ppm(d), 594, 226, 900, 250) > 30)
        # Security: auto-lock after 1 idle minute, proven by idling
        m = len(b.serial())
        check("SEC_PAGE", nav(b, 8, m))
        m = len(b.serial())
        b.click(700, 282)                        # auto-lock row
        check("AUTOLOCK_SET", b.wait_for("[WM] autolock 1", 15, m))
        m = len(b.serial())
        check("AUTOLOCK_FIRES", b.wait_for("[WM] autolock", 90, m))
        time.sleep(1)
        d = b.shot("autolocked")
        check("LOCKED_PIXEL", pixel(read_ppm(d), 300, 300) == LOCK_FILL)
        m = len(b.serial())
        b.click(300, 600)                        # unlock (no PIN); also raises Terminal
        check("UNLOCK2", b.wait_for("[WM] unlock", 15, m))
        time.sleep(1)
        b.click(600, 196)                        # raise Settings above the Terminal
        time.sleep(1)
        # Time: 12-hour clock
        m = len(b.serial())
        check("TIME_PAGE", nav(b, 10, m))
        m = len(b.serial())
        b.click(600, 325)                        # 24h checkbox
        check("H24_OFF", b.wait_for("[WM] h24 0", 15, m))
        time.sleep(2)
        b.shot("clock12")
        # Network: DNS preset cycle
        m = len(b.serial())
        check("NET_PAGE", nav(b, 2, m))
        m = len(b.serial())
        b.click(700, 293)                        # DNS row
        check("DNS_SET", b.wait_for("[WM] dns 223.5.5.5", 15, m))
        # User: rename to Neo
        m = len(b.serial())
        check("USER_PAGE", nav(b, 9, m))
        m = len(b.serial())
        check("NAME_PROMPT", act(b, 700, 337, "[WM] user name prompt", m))
        time.sleep(1)
        for _ in range(6):
            b.key("backspace")
        b.type_text("Neo\n")
        check("NAME_SET", b.wait_for("[WM] user name set", 15, m))
        b.type_text("write /ZZ.ELF x\n")         # an .ELF row for the Apps page
        time.sleep(2)
        # Notifications: toast, history, DND
        m = len(b.serial())
        b.type_text("notify HELLO26\n")
        check("NOTIFY_LOG", b.wait_for("[WM] notify HELLO26", 15, m))
        time.sleep(1)
        d = b.shot("toast")
        check("TOAST_SHOWN", panel_count(read_ppm(d), 950, 36, 1070, 76) > 2000)
        m = len(b.serial())
        check("NOTIF_PAGE", nav(b, 4, m))
        time.sleep(1)
        d = b.shot("history")
        check("HISTORY_INK", bright(read_ppm(d), 594, 332, 1000, 352) > 30)
        m = len(b.serial())
        b.click(600, 261)                        # DND checkbox
        check("DND_ON", b.wait_for("[WM] dnd 1", 15, m))
        time.sleep(9)                            # let the first toast expire
        m = len(b.serial())
        b.type_text("notify QUIET26\n")
        check("NOTIFY_LOG2", b.wait_for("[WM] notify QUIET26", 15, m))
        time.sleep(1)
        d = b.shot("dnd")
        check("TOAST_SUPPRESSED", panel_count(read_ppm(d), 950, 36, 1070, 76) < 200)
        m = len(b.serial())
        b.click(600, 261)                        # DND off
        check("DND_OFF", b.wait_for("[WM] dnd 0", 15, m))
        m = len(b.serial())
        b.type_text("notify BACK26\n")
        check("NOTIFY_LOG3", b.wait_for("[WM] notify BACK26", 15, m))
        time.sleep(1)
        d = b.shot("toast2")
        check("TOAST_BACK", panel_count(read_ppm(d), 950, 36, 1070, 76) > 2000)
        m = len(b.serial())
        check("HISTORY_CLEAR", act(b, 700, 534, "[WM] notif history clear", m))
        # Storage + Apps pages
        m = len(b.serial())
        check("STORAGE_PAGE", nav(b, 5, m))
        time.sleep(1)
        d = b.shot("storage")
        check("STORAGE_INK", bright(read_ppm(d), 594, 254, 1000, 290) > 30)
        m = len(b.serial())
        check("APPS_PAGE", nav(b, 6, m))
        time.sleep(1)
        d = b.shot("apps")
        check("APPS_INK", bright(read_ppm(d), 594, 270, 1000, 340) > 30)
        # Input LAST: setting speed 2 doubles guest mouse motion, so
        # nothing mouse-driven may follow in this boot
        m = len(b.serial())
        check("INPUT_PAGE", nav(b, 7, m))
        m = len(b.serial())
        check("MSPEED_SET", act(b, 750, 291, "[WM] mouse speed 2", m))
        b.type_text("poweroff\n")
        check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 30))
        time.sleep(3)
    finally:
        b.stop()

    b = Boot("2", speed=2)   # mspeed=2 persisted: guest motion is doubled
    try:
        check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        b.resync()
        m = len(b.serial())
        b.click(300, 600)                        # unlock (no PIN set)
        check("UNLOCK_B2", b.wait_for("[WM] unlock", 15, m))
        m = len(b.serial())
        check("AUTOLOCK_PERSISTED", b.wait_for("[WM] autolock", 100, m))
        b.click(300, 600)
        time.sleep(1)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN2", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        # DNS: persisted 223.5.5.5 -> one click advances to 8.8.8.8
        m = len(b.serial())
        check("NET_PAGE2", nav(b, 2, m))
        m = len(b.serial())
        b.click(700, 293)
        check("DNS_PERSISTED", b.wait_for("[WM] dns 8.8.8.8", 15, m))
        # h24: persisted 0 -> one click flips back to 1
        m = len(b.serial())
        check("TIME_PAGE2", nav(b, 10, m))
        m = len(b.serial())
        b.click(600, 325)
        check("H24_PERSISTED", b.wait_for("[WM] h24 1", 15, m))
        # mouse speed: clicking "mid" restores 1; the compensated
        # clicks above only land because motion really is doubled
        m = len(b.serial())
        check("INPUT_PAGE2", nav(b, 7, m))
        m = len(b.serial())
        b.click(686, 291)
        check("MSPEED_PERSISTED", b.wait_for("[WM] mouse speed 1", 15, m))
        b.speed = 1                              # the setting just took effect
        # user name prompt pre-fills the persisted name
        m = len(b.serial())
        check("USER_PAGE2", nav(b, 9, m))
        m = len(b.serial())
        check("NAME_PROMPT2", act(b, 700, 337, "[WM] user name prompt", m))
        time.sleep(1)
        d = b.shot("name2")
        check("NAME_FIELD_INK", bright(read_ppm(d), 460, 318, 560, 344) > 30)
        b.key("esc")
        time.sleep(1)
        m = len(b.serial())
        b.type_text("storagetest\n")
        check("STORAGE_PASS", b.wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        print(f"artifacts: {TMP}")
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O26 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
