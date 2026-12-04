#!/usr/bin/env python3
"""o163 step 5: TLS 1.2 ECDHE acceptance, three rounds in one boot.

The native browser navigates https://10.0.2.2:18443/ three times;
between rounds the host TLS server is restarted with a different
single-cipher restriction and certificate:

  round 1: ECDHE-RSA-AES128-GCM-SHA256   + RSA cert   -> suite 0xC02F
  round 2: ECDHE-ECDSA-AES128-GCM-SHA256 + P-256 cert -> suite 0xC02B
  round 3: AES128-SHA256 (static RSA)    + RSA cert   -> suite 0x003C

Per round, three checks: the serial "[TLS] handshake ok suite=0x.."
names the target suite; "[NET] https ok bytes=" equals the served
page length (69); and no [FAULT] / SFRAME / halting appears in the
serial segment from that round's navigation on. RESULT: x/9 PASS.
Serial snapshots per round go to longos-419/results/o163-roundN-serial.log.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RESULTS = os.path.expanduser("~/workspace/longos-419/results")
BASE = os.path.expanduser("~/workspace/.scratch-o61/o163-state")
TLSLOCAL = os.path.expanduser("~/workspace/.scratch-o61/tls-local")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
URL = "https://10.0.2.2:18443/"
BODY_LEN = 69

ROUNDS = [
    ("round1-ecdhe-rsa",   "cert.pem",   "key.pem",   "ECDHE-RSA-AES128-GCM-SHA256",   0xC02F),
    ("round2-ecdhe-ecdsa", "ec-cert.pem", "ec-key.pem", "ECDHE-ECDSA-AES128-GCM-SHA256", 0xC02B),
    ("round3-static-rsa",  "cert.pem",   "key.pem",   "AES128-SHA256",                  0x003C),
]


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
        self.cmd(f"sendkey {k} {hold}", 0.08)

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.4)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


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


KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
      "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
      "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
      "&": "shift-7", "%": "shift-5", "@": "shift-2",
      ":": "shift-semicolon", "=": "equal", ";": "semicolon",
      "\\": "backslash", ">": "shift-dot", "<": "shift-comma",
      ",": "comma", "#": "shift-3", "!": "shift-1",
      "{": "shift-bracket_left", "}": "shift-bracket_right",
      "[": "bracket_left", "]": "bracket_right", "~": "shift-grave",
      "`": "grave", "^": "shift-6"}


def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch


def seat_move(mon, x, y, settle=2.5):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(settle)


def seat_click(mon, x, y):
    seat_move(mon, x, y, 2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


def start_server(cert, key, ciphers, tag):
    slog = os.path.join(BASE, f"server-{tag}.log")
    if os.path.exists(slog):
        os.unlink(slog)
    env = dict(os.environ)
    env["O163_CERT"] = os.path.join(TLSLOCAL, cert)
    env["O163_KEY"] = os.path.join(TLSLOCAL, key)
    env["O163_CIPHERS"] = ciphers
    env["O163_LOG"] = slog
    p = subprocess.Popen(["python3", os.path.join(TLSLOCAL, "o163_server.py")],
                         env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    t0 = time.time()
    while time.time() - t0 < 20:
        try:
            if "LISTEN" in open(slog).read():
                time.sleep(0.5)
                return p
        except OSError:
            pass
        time.sleep(0.3)
    raise RuntimeError(f"server {tag} did not start")


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO163,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-gpu-pci",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    checks = []

    def nav(url, budget=150):
        m = len(serial())
        seat_click(mon, 300, 85)          # address bar
        time.sleep(0.5)
        type_text(url + "\n")
        ok = wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        return ok, m

    server = None
    try:
        ok = wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
        print("boot READY:", ok, flush=True)
        if not ok:
            print("RESULT: 0/9 PASS")
            return
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        print("browser open:", wait_for("[BROWSE] open", 30), flush=True)
        time.sleep(2)

        for idx, (tag, cert, key, ciphers, want_suite) in enumerate(ROUNDS, 1):
            if server is not None:
                server.terminate()
                try:
                    server.wait(timeout=5)
                except Exception:
                    server.kill()
                time.sleep(1)
            server = start_server(cert, key, ciphers, tag)
            print(f"--- {tag}: server up ({ciphers})", flush=True)
            navok, m = nav(URL)
            seg = serial()[m:]
            suites = re.findall(r"\[TLS\] handshake ok suite=0x([0-9A-Fa-f]+)", seg)
            suite_ok = bool(suites) and int(suites[-1], 16) == want_suite
            print(f"{tag}: nav={navok} suites={suites} want=0x{want_suite:04X} -> {suite_ok}", flush=True)
            checks.append(suite_ok)
            hb = re.findall(r"\[NET\] https ok bytes=([0-9A-Fa-f]+)", seg)
            page_ok = bool(hb) and int(hb[-1], 16) == BODY_LEN
            fails = re.findall(r"\[NET\] https fail ([^\r\n]*)", seg)
            print(f"{tag}: https bytes={hb} want={BODY_LEN} fails={fails} -> {page_ok}", flush=True)
            checks.append(page_ok)
            clean = ("halting" not in seg) and ("[SFRAME]" not in seg) and ("[FAULT]" not in seg)
            print(f"{tag}: clean={clean}", flush=True)
            checks.append(clean)
            snap = os.path.join(RESULTS, f"o163-round{idx}-serial.log")
            with open(snap, "w") as fh:
                fh.write(serial())
            print(f"{tag}: serial snapshot -> {snap}", flush=True)
            try:
                sl = open(os.path.join(BASE, f"server-{tag}.log")).read().strip().splitlines()
                print(f"{tag}: server log: {sl}", flush=True)
            except OSError:
                pass
    finally:
        if server is not None:
            server.terminate()
        try:
            p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            p.kill()
        except Exception:
            pass
    npass = sum(1 for c in checks if c)
    print(f"RESULT: {npass}/{len(checks)} PASS")
    return 0 if npass == len(checks) == 9 else 1


if __name__ == "__main__":
    sys.exit(main())
