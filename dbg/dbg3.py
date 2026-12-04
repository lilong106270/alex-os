#!/usr/bin/env python3
"""Debug: boot, open browser, load the /dyn fixture, dump serial."""
import socket, subprocess, time, os, shutil, sys, threading
sys.path.insert(0, "/home/hatch/workspace/longos-419/fix/longos419/tools")
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
spec = importlib.util.spec_from_file_location("o43", "/home/hatch/workspace/longos-419/fix/longos419/tools/qemu_o43_test.py")
# do NOT import o43 (it runs qemu); re-declare fixture pieces here
LIB_JS = b"print('lib loaded, title=' + document.title);\n"
DYN = open("/home/hatch/workspace/longos-419/fix/longos419/tools/qemu_o43_test.py").read()
import re
m = re.search(r'DYN = b"""(.*?)"""', DYN, re.S)
DYNB = m.group(1).encode()
class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    def log_message(self, *a): pass
    def do_GET(self):
        routes = {"/dyn": ("text/html; charset=utf-8", DYNB), "/lib.js": ("text/javascript", LIB_JS)}
        ct, body = routes.get(self.path, ("text/html", b"404"))
        self.send_response(200 if self.path in routes else 404)
        self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(body))); self.end_headers()
        self.wfile.write(body)
srv = ThreadingHTTPServer(("0.0.0.0", 8126), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/dbg3-run"
shutil.rmtree(TMP, ignore_errors=True); os.makedirs(TMP)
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
def click(tx, ty):
    dx, dy = tx - POS[0], ty - POS[1]
    if dx or dy:
        mon.cmd(f"mouse_move {dx} {dy}", 0.3); POS[0], POS[1] = tx, ty; time.sleep(2.2)
    mon.cmd("mouse_button 1", 0.3); time.sleep(0.5); mon.cmd("mouse_button 0", 0.3); time.sleep(0.8)
try:
    print("boot:", wait_for("[NVMe STORAGE] READY", 90))
    time.sleep(2)
    type_text("gui browser")
    print("browser:", wait_for("[BROWSE] open about:start", 30))
    time.sleep(2)
    click(510, 85); time.sleep(0.5)
    type_text("http://10.0.2.2:8126/dyn")
    print("dyn title:", wait_for("DYN-TITLE-OK", 60))
    time.sleep(20)
finally:
    p.terminate()
print("=== SERIAL (JS/BROWSE lines) ===")
for line in serial().replace("\r", "\n").split("\n"):
    if "[JS]" in line or "BROWSE" in line or "EXCEPTION" in line:
        print(line)
