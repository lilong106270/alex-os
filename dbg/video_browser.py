#!/usr/bin/env python3
"""Record a browser demo video: boot -> browser start page -> styled
page (CSS + PNG/GIF/JPEG) -> dynamic page (JS rewrites text, timer
shows 'fired', counter button clicked twice). Screendumps at each
step are encoded with ffmpeg into an mp4."""
import socket, subprocess, time, os, shutil, sys, threading, io, re
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from PIL import Image

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/video-run"
FRAMES = f"{TMP}/frames"
shutil.rmtree(TMP, ignore_errors=True)
os.makedirs(FRAMES)

# ---------- fixtures ----------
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
STYLED = b"""<html><head><title>Styled demo</title><style>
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
o43src = open(f"{ROOT}/tools/qemu_o43_test.py").read()
DYN = re.search(r'DYN = b"""(.*?)"""', o43src, re.S).group(1).encode()
LIB_JS = b"print('lib loaded, title=' + document.title);\n"

def serve(port, routes):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"
        def log_message(self, *a): pass
        def do_GET(self):
            ct, body = routes.get(self.path, ("text/html", b"404"))
            self.send_response(200 if self.path in routes else 404)
            self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(body))); self.end_headers()
            self.wfile.write(body)
    srv = ThreadingHTTPServer(("0.0.0.0", port), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv
serve(8125, {"/styled": ("text/html; charset=utf-8", STYLED),
             "/pic.png": ("image/png", PNG), "/pic.gif": ("image/gif", GIF), "/pic.jpg": ("image/jpeg", JPG),
             "/plain": ("text/html", b"<html><head><title>PLAIN-OK</title></head><body>plain</body></html>")})
serve(8126, {"/dyn": ("text/html; charset=utf-8", DYN), "/lib.js": ("text/javascript", LIB_JS)})

# ---------- qemu ----------
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"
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
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); self.s.connect(path); self.drain()
    def drain(self):
        self.s.settimeout(0.25)
        try:
            while True:
                if not self.s.recv(65536): break
        except OSError: pass
    def cmd(self, c, wait=0.2):
        self.s.sendall((c + "\n").encode()); time.sleep(wait); self.drain()
time.sleep(1); mon = Mon(sockp)
def serial(): return open(log, "rb").read().decode(errors="replace") if os.path.exists(log) else ""
def wait_for(marker, timeout=60):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial(): return True
        time.sleep(0.3)
    return False
KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus'}
SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7', '*': '8', '(': '9', ')': '0', '_': 'minus', '+': 'equal', '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash', ':': 'semicolon', '"': 'apostrophe', '<': 'comma', '>': 'dot', '?': 'slash', '~': 'grave'}
BASE_EXTRA = {'\\': 'backslash', '[': 'bracket_left', ']': 'bracket_right', ';': 'semicolon', "'": 'apostrophe', ',': 'comma', '=': 'equal', '`': 'grave'}
def keyname(ch):
    if ch in KEYMAP: return KEYMAP[ch]
    if ch in SHIFTED: return 'shift-' + SHIFTED[ch]
    if ch in BASE_EXTRA: return BASE_EXTRA[ch]
    if ch.isupper(): return 'shift-' + ch.lower()
    return ch
def type_text(text, ret=True):
    for ch in text: mon.cmd(f"sendkey {keyname(ch)}", 0.09)
    if ret: mon.cmd("sendkey ret", 0.6)
POS = [640, 400]
def click(tx, ty, settle=1.2):
    dx, dy = tx - POS[0], ty - POS[1]
    if dx or dy:
        mon.cmd(f"mouse_move {dx} {dy}", 0.3); POS[0], POS[1] = tx, ty; time.sleep(settle)
    mon.cmd("mouse_button 1", 0.3); time.sleep(0.4); mon.cmd("mouse_button 0", 0.3); time.sleep(0.6)

frame_n = [0]
def grab(n=1, gap=0.55):
    for _ in range(n):
        path = f"{FRAMES}/f{frame_n[0]:04d}.ppm"
        mon.cmd(f"screendump {path}", 0.5)
        frame_n[0] += 1
        time.sleep(gap)

def read_ppm(path):
    with open(path, "rb") as fh: data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]
def pixel(img, x, y):
    w, h, px = img; o = (y * w + x) * 3
    return px[o], px[o + 1], px[o + 2]
def text_bands(img):
    bands = []
    for yy in range(104, 560):
        n = 0
        for xx in range(122, 1000):
            r, g, b = pixel(img, xx, yy)
            if r > 150 or g > 150 or b > 150: n += 1
        if n > 3:
            if bands and yy - bands[-1][1] <= 6: bands[-1][1] = yy
            else: bands.append([yy, yy])
    return bands

try:
    print("boot:", wait_for("[NVMe STORAGE] READY", 90))
    grab(3)
    type_text("gui browser")
    print("browser:", wait_for("[BROWSE] open about:start", 30))
    time.sleep(2.5); grab(4)
    # styled page
    click(510, 85); time.sleep(0.5)
    type_text("http://10.0.2.2:8125/styled")
    print("styled:", wait_for("CSS-TITLE-OK", 60))
    t0 = time.time()
    while time.time() - t0 < 60 and serial().count("[IMG] ") < 3: time.sleep(0.3)
    time.sleep(2); grab(6)
    # scroll down a touch
    mon.cmd("sendkey pgdn", 0.4); time.sleep(1); grab(3)
    mon.cmd("sendkey pgup", 0.4); time.sleep(1); grab(2)
    # dynamic page
    click(510, 85); time.sleep(0.5)
    type_text("http://10.0.2.2:8126/dyn")
    print("dyn:", wait_for("page script ran", 60))
    time.sleep(1.5); grab(4)
    t0 = time.time()
    while time.time() - t0 < 30 and "timer fired" not in serial():
        mon.cmd("mouse_move 3 0", 0.2); time.sleep(0.7); mon.cmd("mouse_move -3 0", 0.2); time.sleep(0.7)
        grab(1)
    time.sleep(1.5); grab(4)
    # click the counter button (3rd text band)
    img = read_ppm(f"{FRAMES}/f{frame_n[0]-1:04d}.ppm")
    bands = text_bands(img)
    print("bands:", bands)
    if len(bands) >= 3:
        by = (bands[2][0] + bands[2][1]) // 2
        click(200, by); time.sleep(1.2); grab(4)
        img = read_ppm(f"{FRAMES}/f{frame_n[0]-1:04d}.ppm")
        bands = text_bands(img)
        if len(bands) >= 3:
            by = (bands[2][0] + bands[2][1]) // 2
            click(200, by); time.sleep(1.2); grab(5)
    grab(3)
finally:
    p.terminate()
print("frames:", frame_n[0])
out = "/home/hatch/workspace/longos-419/results/o41-3-browser-demo.mp4"
r = subprocess.run(["ffmpeg", "-y", "-framerate", "3", "-i", f"{FRAMES}/f%04d.ppm",
                    "-vf", "scale=1024:-2,format=yuv420p", "-c:v", "libx264", "-preset", "medium", "-crf", "23", out],
                   capture_output=True, text=True)
print("ffmpeg rc:", r.returncode, r.stderr[-300:] if r.returncode else "")
print("video:", out, os.path.getsize(out) if os.path.exists(out) else 0)
