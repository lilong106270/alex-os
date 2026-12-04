#!/usr/bin/env python3
"""QEMU O41-3 acceptance: QuickJS in the kernel + DOM bindings.
Part 1: jstest smoke (engine arithmetic/regexp/JSON/BigInt/Date/
class/Promise through the shell). Part 2: a dynamic fixture page -
external + inline scripts, getElementById/querySelector, textContent
and style writes re-laid out, display:none toggling, setTimeout, and
an onclick counter button clicked through the real mouse path.

Harness note: this suite boots WITHOUT virtio-gpu (GOP framebuffer),
following probes/probe.py - with virtio-gpu attached, QEMU screendump
returns the stale GOP surface instead of the GPU scanout, which makes
every pixel assertion read a frozen boot frame."""
import socket, subprocess, time, os, shutil, sys, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/longos419-o43-run"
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

LIB_JS = b"print('lib loaded, title=' + document.title);\n"
DYN = b"""<html><head><title>DYN-TITLE-OK</title><script src="/lib.js"></script>
<style>#hd { color: #ff2020; }</style></head>
<body>
<h1 id="hd">Hello</h1>
<p id="msg">before</p>
<button id="btn" onclick="bump()">count: 0</button>
<p id="tmr">wait</p>
<script>
var n = 0;
function bump(){ n++; var b = document.getElementById('btn'); b.textContent = 'count: ' + n; print('clicked ' + n + ' text=' + b.textContent); }
document.getElementById('msg').textContent = 'after';
print('msg now: ' + document.getElementById('msg').textContent);
document.getElementById('hd').style.color = '#00ff00';
print('hd color: ' + document.getElementById('hd').style.color);
var t = document.getElementById('tmr');
t.style.display = 'none';
setTimeout(function(){ t.style.display = 'block'; t.textContent = 'fired'; print('timer fired'); }, 400);
print('page script ran');
console.log('qs msg tag=' + document.querySelector('#msg').tagName + ' plen=' + document.querySelectorAll('p').length);
</script>
</body></html>"""

def start_fixture():
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"
        def log_message(self, *a): pass
        def do_GET(self):
            routes = {"/dyn": ("text/html; charset=utf-8", DYN),
                      "/lib.js": ("text/javascript", LIB_JS)}
            ct, body = routes.get(self.path, ("text/html", b"404"))
            self.send_response(200 if self.path in routes else 404)
            self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(body))); self.end_headers()
            self.wfile.write(body)
    srv = ThreadingHTTPServer(("0.0.0.0", 8126), H)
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
        time.sleep(2.2)          # PS/2 queue drains slowly; let the guest settle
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

def bright_count(img, x0, y0, x1, y1):
    n = 0
    for yy in range(y0, y1, 2):
        for xx in range(x0, x1, 2):
            r, g, b = pixel(img, xx, yy)
            if r > 150 and g > 150 and b > 150: n += 1
    return n

def linkc_count(img, x0, y0, x1, y1):
    n = 0
    for yy in range(y0, y1):
        for xx in range(x0, x1):
            if pixel(img, xx, yy) == (0x40, 0xD8, 0xF0): n += 1
    return n

def open_url(url):
    click(510, 85)               # address bar (probe-proven coordinates)
    time.sleep(0.5)
    type_text(url)

CX0, CY0, CX1, CY1 = 122, 104, 1000, 560
def row_ink(img, yy):
    n = 0
    for xx in range(CX0, CX1):
        r, g, b = pixel(img, xx, yy)
        if r > 150 or g > 150 or b > 150: n += 1
    return n

def text_bands(img):
    bands = []
    for yy in range(CY0, CY1):
        if row_ink(img, yy) > 3:
            if bands and yy - bands[-1][1] <= 6: bands[-1][1] = yy
            else: bands.append([yy, yy])
    return bands

def band_ink(img, band):
    n = 0
    for yy in range(band[0], band[1] + 1):
        for xx in range(CX0, 700):
            r, g, b = pixel(img, xx, yy)
            if r > 150 or g > 150 or b > 150: n += 1
    return n

def main():
    try:
        check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 90))
        type_text("jstest")
        ok_end = wait_for("[JS] smoke ok", 120)
        s = serial()
        check("JS_ARITH", "[JS] arith=7" in s)
        check("JS_MAP", "[JS] map=1,4,9" in s)
        check("JS_FIB", "[JS] fib=610" in s)
        check("JS_SIN", "[JS] sin=1" in s)
        check("JS_SQRT2", "[JS] sqrt2=1.414214" in s)
        check("JS_REGEXP", "[JS] re=abc#def" in s)
        check("JS_JSON", '[JS] json={"a":1,"b":[2,3]}' in s)
        check("JS_BIGINT", "[JS] bigint=18446744073709551616" in s)
        check("JS_DATE", "[JS] date0=1970-01-01" in s)
        check("JS_CLASS", "[JS] class=42" in s)
        check("JS_PROMISE", "[JS] promise=99" in s)
        check("JS_SMOKE_OK", ok_end)
        # ---- part 2: dynamic page / DOM ----
        time.sleep(1)
        type_text("gui browser")
        check("BROWSER_OPEN", wait_for("[BROWSE] open about:start", 30))
        time.sleep(2)
        m = len(serial())
        open_url("http://10.0.2.2:8126/dyn")
        check("DYN_LOAD", wait_for("[BROWSE] title DYN-TITLE-OK", 60, m))
        time.sleep(2)
        s = serial()[m:]
        check("DYN_LIB", "[JS] lib loaded, title=DYN-TITLE-OK" in s)
        check("DYN_SCRIPT", "[JS] page script ran" in s)
        check("DYN_MSG_WRITE", "[JS] msg now: after" in s)
        check("DYN_HD_COLOR", "[JS] hd color: #00ff00" in s)
        check("DYN_QS", "[JS] qs msg tag=P plen=2" in s)
        t0 = time.time(); fired = False
        while time.time() - t0 < 45:
            if "[JS] timer fired" in serial()[m:]: fired = True; break
            mon.cmd("mouse_move 5 0", 0.2); time.sleep(1.0)
            mon.cmd("mouse_move -5 0", 0.2); time.sleep(1.0)
        check("DYN_TIMER", fired)
        time.sleep(2)
        img = read_ppm(shot("dyn1"))
        greens = 0
        for yy in range(CY0, CY1):
            for xx in range(CX0, CX1):
                r, g, b = pixel(img, xx, yy)
                if g > 200 and r < 110 and b < 110: greens += 1
        check("DYN_HD_GREEN", greens > 60)
        bands = text_bands(img)
        check("DYN_BANDS4", len(bands) >= 4)
        if len(bands) >= 3:
            btn_band = bands[2]
            click(200, (btn_band[0] + btn_band[1]) // 2)
            check("DYN_CLICK1", wait_for("[JS] clicked 1 text=count: 1", 30, m))
            time.sleep(1.5)
            img2 = read_ppm(shot("dyn2"))
            bands2 = text_bands(img2)
            diff = 0
            if len(bands2) >= 3:
                for yy in range(btn_band[0], btn_band[1] + 1):
                    for xx in range(130, 460):
                        if pixel(img, xx, yy) != pixel(img2, xx, yy): diff += 1
            check("DYN_BTN_INK", diff > 20)   # button label visibly repainted (count: 0 -> count: 1)
            if len(bands2) >= 3:
                click(200, (bands2[2][0] + bands2[2][1]) // 2)
            check("DYN_CLICK2", wait_for("[JS] clicked 2 text=count: 2", 30, m))
        else:
            check("DYN_CLICK1", False); check("DYN_BTN_INK", False); check("DYN_CLICK2", False)
    finally:
        p.terminate()
    ok = all(checks)
    print(f"QEMU O43 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1

sys.exit(main())
