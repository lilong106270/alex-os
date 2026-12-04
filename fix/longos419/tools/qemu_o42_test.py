#!/usr/bin/env python3
"""QEMU O42 acceptance: browser upgrade phase 2 - CSS subset + images.
Fixture page exercises: body background, colored heading (scale 2),
colored paragraph, display:none link (must NOT render), visible link,
text-align:center, font-size large text, and PNG/GIF/JPEG images with
known pixel content."""
import socket, subprocess, time, os, shutil, sys, threading, io
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from PIL import Image

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/longos419-o42-run"
shutil.rmtree(TMP, ignore_errors=True)
os.makedirs(TMP)
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"

checks = []
def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)

def make_images():
    png = Image.new('RGB', (48, 24))
    for y in range(24):
        for x in range(48):
            png.putpixel((x, y), (255, 0, 0) if x < 24 else (0, 255, 0))
    b = io.BytesIO(); png.save(b, 'PNG'); pngb = b.getvalue()
    gif = Image.new('RGB', (48, 24))
    for y in range(24):
        for x in range(48):
            gif.putpixel((x, y), (0, 0, 255) if y < 12 else (255, 255, 0))
    b = io.BytesIO(); gif.save(b, 'GIF'); gifb = b.getvalue()
    jpg = Image.new('RGB', (48, 24), (200, 40, 200))
    b = io.BytesIO(); jpg.save(b, 'JPEG', quality=92); jpgb = b.getvalue()
    return pngb, gifb, jpgb

PNG, GIF, JPG = make_images()
STYLED = b"""<html><head><title>CSS-TITLE-OK</title><style>
body { background: #102040; }
p { margin: 0; }
h1 { color: #ff2020; }
.gone { display: none; }
.center { text-align: center; }
.big { font-size: 32px; }
.note { color: #20ff20; }
</style></head><body>
<h1>REDHEAD</h1>
<p class="note">GREENNOTE words here</p>
<p class="gone"><a href="/x">GONELINK</a></p>
<p><a href="/plain">VISLINK</a></p>
<p class="center">CENTERED</p>
<p class="big">BIGTEXT</p>
<p><img src="/pic.png"></p>
<p><img src="/pic.gif"></p>
<p><img src="/pic.jpg"></p>
</body></html>"""

def start_fixture():
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"
        def log_message(self, *a): pass
        def do_GET(self):
            routes = {"/styled": ("text/html; charset=utf-8", STYLED),
                      "/pic.png": ("image/png", PNG),
                      "/pic.gif": ("image/gif", GIF),
                      "/pic.jpg": ("image/jpeg", JPG),
                      "/plain": ("text/html", b"<html><head><title>PLAIN-OK</title></head><body>plain</body></html>")}
            ct, body = routes.get(self.path, ("text/html", b"404"))
            self.send_response(200 if self.path in routes else 404)
            self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(body))); self.end_headers()
            self.wfile.write(body)
    srv = ThreadingHTTPServer(("0.0.0.0", 8125), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv

start_fixture()
p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
    "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
    "-display", "none", "-serial", f"file:{log}", "-monitor", f"unix:{sockp},server=on,wait=off",
    "-no-reboot"], stdout=open(f"{TMP}/qemu.stderr", "wb"), stderr=subprocess.STDOUT)

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.drain()
    def drain(self):
        self.s.settimeout(0.25)
        try:
            while True:
                if not self.s.recv(65536): break
        except OSError:
            pass
    def cmd(self, c, wait=0.2):
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        self.drain()

time.sleep(1)
mon = Mon(sockp)

def serial():
    return open(log, "rb").read().decode(errors="replace") if os.path.exists(log) else ""

def wait_for(marker, timeout=40, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial()[since:]: return True
        time.sleep(0.3)
    return False

KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus'}
SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7',
           '*': '8', '(': '9', ')': '0', '_': 'minus', '+': 'equal',
           '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash',
           ':': 'semicolon', '"': 'apostrophe', '<': 'comma', '>': 'dot',
           '?': 'slash', '~': 'grave'}
BASE_EXTRA = {'\\': 'backslash', '[': 'bracket_left', ']': 'bracket_right',
              ';': 'semicolon', "'": 'apostrophe', ',': 'comma', '=': 'equal', '`': 'grave'}
def keyname(ch):
    if ch in KEYMAP: return KEYMAP[ch]
    if ch in SHIFTED: return 'shift-' + SHIFTED[ch]
    if ch in BASE_EXTRA: return BASE_EXTRA[ch]
    if ch.isupper(): return 'shift-' + ch.lower()
    return ch

def type_text(text, ret=True):
    for ch in text:
        mon.cmd(f"sendkey {keyname(ch)}", 0.09)
    if ret: mon.cmd("sendkey ret", 0.6)

POS = [640, 400]
def click(tx, ty):
    dx, dy = tx - POS[0], ty - POS[1]
    if dx or dy:
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        POS[0], POS[1] = tx, ty
        time.sleep(2.2)
    mon.cmd("mouse_button 1", 0.3)
    time.sleep(0.5)
    mon.cmd("mouse_button 0", 0.3)
    time.sleep(0.8)

def shot(name):
    path = f"{TMP}/{name}.ppm"
    mon.cmd(f"screendump {path}", 1.2)
    return path

def read_ppm(path):
    with open(path, "rb") as fh: data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]

def pixel(img, x, y):
    w, h, px = img
    o = (y * w + x) * 3
    return px[o], px[o + 1], px[o + 2]

# content region in absolute screen coords (window 110,46; content 122,104)
CX0, CY0, CX1, CY1 = 122, 104, 922, 540
def find_color(img, pred):
    pts = []
    for yy in range(CY0, CY1):
        for xx in range(CX0, CX1):
            if pred(pixel(img, xx, yy)): pts.append((xx, yy))
    return pts

def main():
    try:
        check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 90))
        time.sleep(2)
        type_text("gui browser")
        check("BROWSER_OPEN", wait_for("[BROWSE] open about:start", 30))
        time.sleep(3)
        m = len(serial())
        click(510, 85)
        time.sleep(0.5)
        type_text("http://10.0.2.2:8125/styled")
        check("CSS_LOAD", wait_for("[BROWSE] title CSS-TITLE-OK", 90, m))
        s = serial()[m:]
        check("CSS_RULES", "[CSS] rules" in s)
        t0 = time.time(); ok3 = False
        while time.time() - t0 < 90:
            if serial()[m:].count("[IMG] ") >= 3: ok3 = True; break
            time.sleep(0.3)
        check("IMG_FETCH3", ok3)
        time.sleep(3)
        img = read_ppm(shot("styled"))
        r, g, b = pixel(img, 760, 520)
        check("BODY_BG", abs(r - 0x10) <= 3 and abs(g - 0x20) <= 3 and abs(b - 0x40) <= 3)
        reds = find_color(img, lambda c: c[0] > 200 and c[1] < 90 and c[2] < 90)
        check("H1_RED", len(reds) > 60)
        greens = find_color(img, lambda c: c[1] > 200 and c[0] < 110 and c[2] < 110)
        check("NOTE_GREEN", len(greens) > 60)
        linkpx = find_color(img, lambda c: c == (0x40, 0xD8, 0xF0))
        check("LINK_VIS_ONLY", 60 < len(linkpx) < 430)
        # centering: centroid of bright pixels in the CENTERED line band
        # locate bands by scanning rows for text ink per row
        def row_ink(yy):
            n = 0
            for xx in range(CX0, CX1):
                r2, g2, b2 = pixel(img, xx, yy)
                if r2 > 150 and g2 > 150 and b2 > 150: n += 1
            return n
        bands = []
        for yy in range(CY0, CY1):
            if row_ink(yy) > 3:
                if bands and yy - bands[-1][1] <= 6: bands[-1][1] = yy
                else: bands.append([yy, yy])
        # BIGTEXT at scale 2: 7 chars span ~112 px wide (56 at scale 1)
        # and ~20 ink rows with this font's ink box.
        big_ok = False
        for bb in bands:
            xs2 = []
            for yy in range(bb[0], bb[1] + 1):
                for xx in range(CX0, CX1):
                    r2, g2, b2 = pixel(img, xx, yy)
                    if r2 > 150 and g2 > 150 and b2 > 150: xs2.append(xx)
            if xs2 and max(xs2) - min(xs2) >= 96 and bb[1] - bb[0] + 1 >= 18: big_ok = True
        check("BIG_FONT", big_ok)
        cen_ok = False
        for bb in bands:
            if 9 <= bb[1] - bb[0] + 1 <= 22:
                xs = []
                for yy in range(bb[0], bb[1] + 1):
                    for xx in range(CX0, CX1):
                        r2, g2, b2 = pixel(img, xx, yy)
                        if r2 > 150 and g2 > 150 and b2 > 150: xs.append(xx)
                if xs:
                    cx = sum(xs) / len(xs)
                    cen_ok = cen_ok or abs(cx - (CX0 + CX1) / 2) < 70
        check("CENTERED", cen_ok)
        png_pts = find_color(img, lambda c: c == (255, 0, 0))
        gif_pts = find_color(img, lambda c: c == (0, 0, 255))
        jpg_pts = find_color(img, lambda c: abs(c[0] - 200) <= 10 and abs(c[1] - 40) <= 10 and abs(c[2] - 200) <= 10)
        check("IMG_PNG", len(png_pts) > 200)
        check("IMG_GIF", len(gif_pts) > 200)
        check("IMG_JPG", len(jpg_pts) > 200)
        if png_pts and gif_pts and jpg_pts:
            check("IMG_ORDER", png_pts[0][1] < gif_pts[0][1] < jpg_pts[0][1])
        else:
            check("IMG_ORDER", False)
    finally:
        p.terminate()
        try: p.wait(timeout=10)
        except subprocess.TimeoutExpired: p.kill()
    ok = all(checks)
    print(f"QEMU O42 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
