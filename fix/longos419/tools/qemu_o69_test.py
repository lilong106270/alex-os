#!/usr/bin/env python3
"""QEMU O69 acceptance: the built-in AI assistant app.

A mock OpenAI-compatible server runs on the host (guest reaches it at
10.0.2.2 via slirp user networking). The test opens the AI window,
sets the endpoint through the real prompt form (URL character set),
asks a question, and asserts: the request the server received is a
well-formed chat-completions POST, and the canned reply lands in the
guest transcript ([AI] reply ok ... MOCK-REPLY-42 on serial).

Checks: AI_OPEN / AI_PROMPT / AI_CFG_SAVED / AI_POST_SEEN /
AI_REQ_WELLFORMED / AI_REPLY_OK / NO_TRIPLE
"""
import os, socket, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o69-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []

MOCK_PORT = 18099
MOCK_REPLY = "MOCK-REPLY-42 the mock assistant is alive"
received = {}


class MockHandler(BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(n) if n else b""
        received["path"] = self.path
        received["body"] = body.decode("utf-8", errors="replace")
        received["auth"] = self.headers.get("Authorization", "")
        payload = ('{"id":"chatcmpl-mock","object":"chat.completion","choices":[{"index":0,'
                   '"message":{"role":"assistant","content":"' + MOCK_REPLY + '"},'
                   '"finish_reason":"stop"}],"usage":{"total_tokens":9}}').encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *a):
        pass


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self):
        self.sock = f"{TMP}/mon.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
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

    def wait_for(self, needle, timeout, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        km = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
              "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
              "+": "shift-equal", "*": "shift-8", "|": "shift-backslash", "?": "shift-slash",
              '"': "shift-apostrophe", "'": "apostrophe", "&": "shift-7",
              ":": "shift-semicolon", "=": "equal", ",": "comma", "%": "shift-5",
              "#": "shift-3", "@": "shift-2", "!": "shift-1", "~": "shift-grave",
              "[": "bracket_left", "]": "bracket_right", ";": "semicolon",
              "<": "shift-comma", ">": "shift-dot"}
        for ch in text:
            if ch in km: self.key(km[ch])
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
            if sdx == 0 and sdy == 0:
                break
            self.cmd(f"mouse_move {sdx} {sdy}", 0.35)
            self.pos = [gx, gy]
            time.sleep(2.6)

    def click(self, tx, ty):
        self.move_to(tx, ty)
        time.sleep(1.0)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)

    def stop(self):
        self.cmd("quit", 0.5)
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.terminate()
            try:
                self.p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.p.kill()


def main():
    server = ThreadingHTTPServer(("0.0.0.0", MOCK_PORT), MockHandler)
    th = threading.Thread(target=server.serve_forever, daemon=True)
    th.start()
    b = Boot()
    try:
        check("BOOTED", b.wait_for("[AHCI INIT] PASS", 120))
        time.sleep(3)
        m = len(b.serial())
        b.type_text("gui ai\n")
        check("AI_OPEN", b.wait_for("[WM] open ai", 20, m))
        time.sleep(1)
        m = len(b.serial())
        b.click(366, 158)      # endpoint button (AI window at 330,120; content top 144)
        check("AI_PROMPT", b.wait_for("[WM] ai prompt", 15, m))
        time.sleep(1)
        for _ in range(56):    # clear the prefilled default URL
            b.key("backspace")
        b.type_text(f"http://10.0.2.2:{MOCK_PORT}/v1/chat/completions\n")
        check("AI_CFG_SAVED", b.wait_for("[WM] ai cfg set", 15, m))
        time.sleep(1)
        m = len(b.serial())
        b.type_text("hello mock\n")
        check("AI_POST_SEEN", b.wait_for("[AI] POST 10.0.2.2", 20, m))
        check("AI_REPLY_OK", b.wait_for("MOCK-REPLY-42", 30, m))
        body = received.get("body", "")
        check("AI_REQ_WELLFORMED",
              received.get("path") == "/v1/chat/completions"
              and '"model":"deepseek-chat"' in body
              and '"content":"hello mock"' in body)
        s = b.serial()
        check("NO_TRIPLE", "Triple fault" not in s and "#UD" not in s)
    finally:
        b.stop()
        server.shutdown()
    print(f"O69 RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
