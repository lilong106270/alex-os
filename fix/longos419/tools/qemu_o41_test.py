#!/usr/bin/env python3
"""QEMU O41 acceptance: browser upgrade phase 1.
Real-page fetching (512 KiB buffer, streaming HTTP, redirect
following), UTF-8/GBK/Big5 decoding, entities, big pages.

Harness note: this suite boots WITHOUT virtio-gpu (GOP framebuffer),
following probes/probe.py - with virtio-gpu attached, QEMU screendump
returns the stale GOP surface instead of the GPU scanout, which makes
every pixel assertion read a frozen boot frame."""
import socket, subprocess, time, os, shutil, sys, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/longos419-o41-run"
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

# ---------------- fixture server ----------------
def start_fixture():
    filler = "".join(f"<p>Paragraph {k}: the quick brown fox jumps over the lazy dog, again and again, 0123456789. Pack my box with five dozen liquor jugs, once more, 9876543210!</p>" for k in range(450))
    pages = {}
    pages["/big"] = ("text/html; charset=utf-8", ("<html><head><title>BIG-TITLE-OK</title></head><body><h1>Big page</h1>" + filler + '<p>end <a href="/utf8">BIGENDLINK</a></p></body></html>').encode())
    pages["/utf8"] = ("text/html; charset=utf-8", "<html><head><title>UTF8-TITLE-OK 中文标题</title></head><body><h1>中文标题测试</h1><p>这是一个中文段落，用来验证 UTF-8 渲染。UTF8-TAIL</p></body></html>".encode("utf-8"))
    pages["/gbk"] = ("text/html", ("<html><head><meta charset=gb2312><title>GBK-TITLE-OK 中文标题</title></head><body><h1>简体中文页面</h1><p>GBK-TAIL</p></body></html>").encode("gbk"))
    pages["/big5"] = ("text/html", ("<html><head><meta charset=big5><title>BIG5-TITLE-OK 繁體標題</title></head><body><h1>繁體中文頁面</h1><p>BIG5-TAIL</p></body></html>").encode("big5"))
    pages["/entities"] = ("text/html; charset=utf-8", b"<html><head><title>ENT-TITLE-OK</title></head><body><p>Tom &amp; Jerry &lt;tag&gt; &copy; 2026 &hellip;</p><p><a href=\"/utf8\">&#x4E2D;&#x6587;ENTLINK</a></p></body></html>")
    pages["/table"] = ("text/html; charset=utf-8", b"<html><head><title>TABLE-TITLE-OK</title></head><body><table><tr><th>Name</th><th>Value</th></tr><tr><td>A1</td><td>B2</td></tr></table><form><input type=text placeholder=SEARCHBOX> <input type=submit value=GO></form><p><img alt=PICALT src=x.png></p></body></html>")
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"
        def log_message(self, *a): pass
        def do_GET(self):
            if self.path in ("/redir", "/redir2"):
                loc = "/utf8" if self.path == "/redir" else "http://10.0.2.2:8124/gbk"
                self.send_response(302); self.send_header("Location", loc); self.send_header("Content-Length", "0"); self.end_headers(); return
            ct, body = pages.get(self.path, ("text/html", b"<html><body>404</body></html>"))
            self.send_response(200 if self.path in pages else 404)
            self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(body))); self.end_headers()
            self.wfile.write(body)
    srv = ThreadingHTTPServer(("0.0.0.0", 8124), H)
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

def main():
    try:
        check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 90))
        time.sleep(2)
        type_text("gui browser")
        check("BROWSER_OPEN", wait_for("[BROWSE] open about:start", 30))
        time.sleep(3)
        m = len(serial())
        open_url("http://10.0.2.2:8124/utf8")
        check("UTF8_LOAD", wait_for("[BROWSE] title UTF8-TITLE-OK", 60, m))
        check("UTF8_STATUS200", "[BROWSE] status 000000C8" in serial()[m:])
        img = read_ppm(shot("utf8"))
        check("UTF8_INK", bright_count(img, 122, 104, 930, 520) > 250)   # calibrated: the small fixture page yields ~398
        m = len(serial())
        open_url("http://10.0.2.2:8124/gbk")
        check("GBK_TITLE_UTF8", wait_for("GBK-TITLE-OK", 60, m) and "中文标题" in serial()[m:])
        m = len(serial())
        open_url("http://10.0.2.2:8124/big5")
        check("BIG5_TITLE_UTF8", wait_for("BIG5-TITLE-OK", 60, m) and "繁體標題" in serial()[m:])
        m = len(serial())
        open_url("http://10.0.2.2:8124/redir")
        check("REDIRECT", wait_for("[BROWSE] redirect 0000012E", 60, m) and wait_for("[BROWSE] title UTF8-TITLE-OK", 30, m))
        m = len(serial())
        open_url("http://10.0.2.2:8124/big")
        ok_big = wait_for("[BROWSE] loaded bytes=", 90, m)
        import re as _re
        vals = _re.findall(r"\[BROWSE\] loaded bytes=([0-9A-F]{8})", serial()[m:])
        check("BIG_BYTES", ok_big and vals and int(vals[-1], 16) > 0xF000)
        click(200, 200)          # body (filler text, no links) to focus content
        for _ in range(160):
            mon.cmd("sendkey pgdn", 0.12)
        time.sleep(1.5)
        img = read_ppm(shot("bigend"))
        check("BIG_END_LINK", linkc_count(img, 122, 104, 930, 520) > 30)
        m = len(serial())
        open_url("http://10.0.2.2:8124/entities")
        check("ENT_LOAD", wait_for("[BROWSE] title ENT-TITLE-OK", 60, m))
        img = read_ppm(shot("ent"))
        check("ENT_LINK", linkc_count(img, 122, 104, 930, 520) > 30)
        m = len(serial())
        open_url("http://10.0.2.2:8124/table")
        check("TABLE_LOAD", wait_for("[BROWSE] title TABLE-TITLE-OK", 60, m))
    finally:
        p.terminate()
        try: p.wait(timeout=10)
        except subprocess.TimeoutExpired: p.kill()
    ok = all(checks)
    print(f"QEMU O41 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
