#!/usr/bin/env python3
"""Wallpaper step acceptance: Settings > Display background picker.

GOP-only rig (std VGA, same as demo_jsstack). Drives the real UI:
unlock -> Settings -> Display page -> click each new swatch and
pixel-check the bare desktop from screendumps; then a start-menu
open/close ghost check over a pattern, then a full QEMU reboot to
prove /SYS.CFG persistence. Expected pattern colors are recomputed
here with the same integer math as desktop.c (C trunc division).
"""
import os, shutil, socket, subprocess, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/wallpaper/state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK = f"{BASE}/mon.sock"
W, H = 1280, 800

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 60
        while True:
            try:
                self.s.connect(path)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.3)
        self.pos = [640, 400]
        self.drain()
    def drain(self):
        self.s.settimeout(0.2)
        try:
            while True:
                if not self.s.recv(65536):
                    break
        except OSError:
            pass
    def cmd(self, c, wait=0.12):
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return
        time.sleep(wait)
        self.drain()
    def move(self, x, y, settle=0.0):
        while self.pos[0] != x or self.pos[1] != y:
            dx = max(-140, min(140, x - self.pos[0]))
            dy = max(-140, min(140, y - self.pos[1]))
            self.cmd(f"mouse_move {dx} {dy}", 0.25)
            self.pos[0] += dx
            self.pos[1] += dy
            time.sleep(0.3)
        if settle:
            time.sleep(settle)
    def click(self, x, y, settle=2.0):
        self.move(x, y, settle)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.6)
    def dump(self, name):
        p = f"{BASE}/{name}.ppm"
        self.cmd(f"screendump {p}", 0.8)
        time.sleep(0.4)
        return p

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

def px(path, x, y):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w = int(parts[1].split()[0])
    pix = parts[3]
    o = (y * w + x) * 3
    return (pix[o] << 16) | (pix[o + 1] << 8) | pix[o + 2]

def tdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q

def lerp(a, b, t, span):
    if span <= 0:
        return b
    t = max(0, min(t, span))
    out = 0
    for sh in (16, 8, 0):
        av, bv = (a >> sh) & 255, (b >> sh) & 255
        out |= (av + tdiv((bv - av) * t, span)) << sh
    return out

def twilight_at(y):
    mid = H * 55 // 100
    if y < mid:
        return lerp(0x00081024, 0x00183A5E, y, mid)
    return lerp(0x00183A5E, 0x000E5A6E, y - mid, H - mid)

def hills_sky_at(y):
    return lerp(0x000D1622, 0x001C3049, y, H)

def star_cells():
    """All star rects (x, y, w, h, color) of the starfield pattern."""
    out = []
    for cyi in range(0, H // 97 + 1):
        for cxi in range(0, W // 113 + 1):
            hh = ((cxi * 73856093) ^ (cyi * 19349663)) & 0xFFFFFFFF
            sx = cxi * 113 + (hh % 89) + 8
            sy = cyi * 97 + ((hh >> 8) % 73) + 8
            if (hh >> 16) % 7 == 0:
                out.append((sx - 1, sy, 3, 1)); out.append((sx, sy - 1, 1, 3))
            else:
                out.append((sx, sy, 2, 2))
    return out

STARS = star_cells()
def star_free(x, y):
    if x % 64 == 0 or y % 64 == 0:
        return False
    for (sx, sy, sw, sh) in STARS:
        if sx <= x < sx + sw and sy <= y < sy + sh:
            return False
    return True

checks = []
def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)

def boot():
    p = subprocess.Popen(
        ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
         "-cpu", "qemu64", "-m", "1024",
         "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
         "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
         "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
         "-drive", f"if=none,id=d1,format=raw,file={BASE}/nvme-data.raw",
         "-device", "nvme,drive=d1,serial=LONGOSWP",
         "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
         "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
         "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    return p, Mon(SOCK)

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", f"{BASE}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])

    p, mon = boot()
    try:
        check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 240))
        time.sleep(6)
        mon.click(640, 400)
        check("UNLOCK", wait_for("[WM] unlock", 30))
        time.sleep(4)
        d = mon.dump("s0-default")
        check("DEFAULT_BG", px(d, 300, 100) == 0x00101820)

        mon.click(48, 785)                  # start menu
        time.sleep(3)
        mon.click(396, 601)                 # Settings tile
        check("SETTINGS_OPEN", wait_for("[WM] open settings", 30))
        time.sleep(3.5)
        m = len(serial())
        mon.click(520, 265)                 # Display page (nav index 1, row y 253..278)
        check("DISPLAY_PAGE", wait_for("settings page 1", 30, m))
        time.sleep(2.5)

        m = len(serial())
        mon.click(672, 326)                 # solid: 纯黑 (i=1)
        check("BGSET_SOLID", wait_for("[WM] bg set", 30, m))
        time.sleep(2)
        d = mon.dump("s1-black")
        check("SOLID_BLACK_P1", px(d, 640, 730) == 0x00000000)
        check("SOLID_BLACK_P2", px(d, 300, 100) == 0x00000000)

        m = len(serial())
        mon.click(616, 402)                 # pattern: 暮光 (i=6)
        check("BGSET_TWILIGHT", wait_for("[WM] bg set", 30, m))
        time.sleep(2)
        d = mon.dump("s2-twilight")
        check("TWILIGHT_TOP", px(d, 300, 100) == twilight_at(100))
        check("TWILIGHT_BOT", px(d, 640, 730) == twilight_at(730))
        check("TWILIGHT_GRADIENT", twilight_at(100) != twilight_at(730))

        m = len(serial())
        mon.click(672, 402)                 # pattern: 星野 (i=7)
        check("BGSET_STARS", wait_for("[WM] bg set", 30, m))
        time.sleep(2)
        d = mon.dump("s3-stars")
        base_pt = next(((x, y) for (x, y) in [(650, 735), (300, 101), (500, 733), (201, 499)]
                        if star_free(x, y)), None)
        check("STAR_BASE_PT_FOUND", base_pt is not None)
        if base_pt:
            check("STAR_BASE", px(d, *base_pt) == 0x000A0E18)
        line_pt = (640, 735)
        check("STAR_GRIDLINE", px(d, *line_pt) == 0x00162430)

        m = len(serial())
        mon.click(728, 402)                 # pattern: 山峦 (i=8)
        check("BGSET_HILLS", wait_for("[WM] bg set", 30, m))
        time.sleep(2)
        d = mon.dump("s4-hills")
        check("HILLS_SKY", px(d, 300, 100) == hills_sky_at(100))
        check("HILLS_NEAR", px(d, 640, 730) == 0x000C1A14)

        mon.click(1013, 202)                # close Settings
        time.sleep(2.5)
        d = mon.dump("s5-vacated")
        # (700,300) was Settings interior, is bare desktop now (the
        # default Terminal window only spans y 368..716): the vacated
        # repaint must show the hills sky, not the solid base color.
        check("VACATED_PATTERN", px(d, 700, 300) == hills_sky_at(300))
        # start-menu overlay ghost check: (200,740) is inside the menu
        # rect (4..476 x 388..768), below the Terminal window and
        # above the taskbar - bare desktop the menu covered.
        mon.click(48, 785)
        time.sleep(3)
        mon.click(900, 400)                 # click elsewhere: menu closes
        time.sleep(3)
        d = mon.dump("s6-menu-ghost")
        check("MENU_GHOST", px(d, 200, 740) == 0x000C1A14)
        check("NO_HALT_1", "halting" not in serial() and "[FAULT]" not in serial())
    finally:
        try:
            mon.cmd("quit")
        except Exception:
            pass
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()

    # ---- reboot: same disks, wallpaper must persist ----
    os.remove(LOG)
    p, mon = boot()
    try:
        check("REBOOT_READY", wait_for("[NVMe STORAGE] READY", 240))
        time.sleep(6)
        mon.click(640, 400)
        check("REBOOT_UNLOCK", wait_for("[WM] unlock", 30))
        time.sleep(4)
        d = mon.dump("s7-persist")
        check("PERSIST_SKY", px(d, 300, 100) == hills_sky_at(100))
        check("PERSIST_NEAR", px(d, 640, 730) == 0x000C1A14)
        check("NO_HALT_2", "halting" not in serial() and "[FAULT]" not in serial())
    finally:
        try:
            mon.cmd("quit")
        except Exception:
            pass
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()

    print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)

if __name__ == "__main__":
    main()
