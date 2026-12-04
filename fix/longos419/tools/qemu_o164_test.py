#!/usr/bin/env python3
"""o164: TLS 1.3 acceptance, four rounds in one boot.

The native browser navigates https://10.0.2.2:18443/ four times;
between rounds the host TLS server is restarted with different
constraints:

  round 1: openssl s_server -tls1_3, suites pinned to
           TLS_AES_128_GCM_SHA256 (0x1301), RSA cert
  round 2: openssl s_server -tls1_3, suites pinned to
           TLS_AES_128_GCM_SHA256 (0x1301), EC (P-256) cert
  round 3: openssl s_server -tls1_3, suites pinned to
           TLS_AES_256_GCM_SHA384 (0x1302), RSA cert
  round 4: python server, TLS 1.2 only, ECDHE-RSA-AES128-GCM-SHA256
           -> the 1.2 path must negotiate 0xC02F (no regression)

openssl s_server -www serves its own status page (not the fixture
page), so rounds 1-3 check: serial "[TLS] handshake ok ver=1.3
suite=0x0000130x" (or the 1.2 line in round 4), "[NET] https ok
bytes=" > 0, and a clean serial segment (no [FAULT]/SFRAME/
halting). Round 4 additionally checks the exact fixture page length
(73). RESULT: x/12 PASS (4 rounds x 3 checks).
Serial snapshots go to longos-419/results/o164-roundN-serial.log.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RESULTS = os.path.expanduser("~/workspace/longos-419/results")
BASE = os.path.expanduser("~/workspace/.scratch-o61/o164-state")
TLSLOCAL = os.path.expanduser("~/workspace/.scratch-o61/tls-local")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
URL = "https://10.0.2.2:18443/"
BODY_LEN = 73

# (tag, kind, cert, key, pin, want_suite, want_marker, exact_len)
ROUNDS = [
    ("round1-13-rsa-1301", "openssl", "cert.pem",    "key.pem",    "TLS_AES_128_GCM_SHA256", 0x1301, "ver=1.3", None),
    ("round2-13-ec-1301",  "openssl", "ec-cert.pem", "ec-key.pem", "TLS_AES_128_GCM_SHA256", 0x1301, "ver=1.3", None),
    ("round3-13-rsa-1302", "openssl", "cert.pem",    "key.pem",    "TLS_AES_256_GCM_SHA384", 0x1302, "ver=1.3", None),
    ("round4-12-ecdhe",    "python",  "cert.pem",    "key.pem",    "ECDHE-RSA-AES128-GCM-SHA256", 0xC02F, None, BODY_LEN),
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


def start_server(kind, cert, key, pin, tag):
    slog = os.path.join(BASE, f"server-{tag}.log")
    if os.path.exists(slog):
        os.unlink(slog)
    site = os.path.expanduser("~/workspace/.scratch-o61/o164-site")
    if kind == "openssl":
        cmd = ["openssl", "s_server", "-accept", "18443",
               "-cert", os.path.join(TLSLOCAL, cert),
               "-key", os.path.join(TLSLOCAL, key),
               "-tls1_3", "-ciphersuites", pin,
               "-WWW", "-naccept", "6"]
        with open(slog, "wb") as lf:
            p = subprocess.Popen(cmd, cwd=site, stdout=lf, stderr=subprocess.STDOUT,
                                 stdin=subprocess.DEVNULL)
        t0 = time.time()
        while time.time() - t0 < 20:
            try:
                with socket.create_connection(("127.0.0.1", 18443), timeout=1):
                    pass
                time.sleep(0.5)
                return p
            except OSError:
                time.sleep(0.3)
        raise RuntimeError(f"openssl server {tag} did not start")
    env = dict(os.environ)
    env["O164_CERT"] = os.path.join(TLSLOCAL, cert)
    env["O164_KEY"] = os.path.join(TLSLOCAL, key)
    env["O164_VER"] = "12"
    env["O164_CIPHERS"] = pin
    env["O164_SITE"] = site
    env["O164_LOG"] = slog
    p = subprocess.Popen(["python3", os.path.join(TLSLOCAL, "o164_server.py")],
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
    raise RuntimeError(f"python server {tag} did not start")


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
        "-device", "nvme,serial=LONGOSO164,id=nv0",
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
            print("RESULT: 0/12 PASS")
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

        for idx, (tag, kind, cert, key, pin, want_suite, marker, exact_len) in enumerate(ROUNDS, 1):
            if server is not None:
                server.terminate()
                try:
                    server.wait(timeout=5)
                except Exception:
                    server.kill()
                time.sleep(1)
            server = start_server(kind, cert, key, pin, tag)
            print(f"--- {tag}: server up ({kind}, {pin})", flush=True)
            navok, m = nav(URL)
            seg = serial()[m:]
            if marker:   # 1.3 rounds: the ok line carries the full value
                ok13 = [s for s in re.findall(r"\[TLS\] handshake ok ver=1\.3 suite=0x([0-9A-Fa-f]+)", seg) if len(s) <= 8]
                tk13 = [s for s in re.findall(r"\[TLS\] ticket stored [^\r\n]*suite=0x([0-9A-Fa-f]+)", seg) if len(s) <= 8]
                suite_ok = any(int(s, 16) == want_suite for s in ok13 + tk13)
                print(f"{tag}: nav={navok} ver13 suites={ok13} tickets={tk13} want=0x{want_suite:04X} -> {suite_ok}", flush=True)
            else:        # 1.2 spot-check: o163-style line "suite=0xC02F"
                suites = [s for s in re.findall(r"\[TLS\] handshake ok suite=0x([0-9A-Fa-f]+)", seg) if len(s) <= 8]
                tkts = [s for s in re.findall(r"\[TLS\] ticket stored [^\r\n]*suite=0x([0-9A-Fa-f]+)", seg) if len(s) <= 8]
                suite_ok = any(int(s, 16) == want_suite for s in suites + tkts)
                print(f"{tag}: nav={navok} suites={suites} tickets={tkts} want=0x{want_suite:04X} -> {suite_ok}", flush=True)
            checks.append(suite_ok)
            hb = re.findall(r"\[NET\] https ok bytes=([0-9A-Fa-f]+)", seg)
            if exact_len is not None:
                page_ok = bool(hb) and int(hb[-1], 16) == exact_len
            else:
                page_ok = bool(hb) and int(hb[-1], 16) > 0
            fails = re.findall(r"\[NET\] https fail ([^\r\n]*)", seg)
            print(f"{tag}: https bytes={hb} exact={exact_len} fails={fails} -> {page_ok}", flush=True)
            checks.append(page_ok)
            clean = ("halting" not in seg) and ("[SFRAME]" not in seg) and ("[FAULT]" not in seg)
            print(f"{tag}: clean={clean}", flush=True)
            checks.append(clean)
            snap = os.path.join(RESULTS, f"o164-round{idx}-serial.log")
            with open(snap, "w") as fh:
                fh.write(serial())
            print(f"{tag}: serial snapshot -> {snap}", flush=True)
            try:
                sl = open(os.path.join(BASE, f"server-{tag}.log")).read().strip().splitlines()
                print(f"{tag}: server log tail: {sl[-3:]}", flush=True)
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
    return 0 if npass == len(checks) == 12 else 1


if __name__ == "__main__":
    sys.exit(main())
