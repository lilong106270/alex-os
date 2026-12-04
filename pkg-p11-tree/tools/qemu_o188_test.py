#!/usr/bin/env python3
"""o188: WebSocket wss:// (TLS 1.3 + 1.2, per-session TLS).
Single boot (fresh disk): W1 wss handshake + text/binary echo + close
(1000/wasClean/readyState 3), W2 70 KiB frame + timers keep ticking,
W3 fragments (/frag) + ping/pong (/ping, server-side PONG-OK), W4
4 concurrent + 5th constructor throw, W4b handshake failure to
/notws (error + close 1006, readyState 3, no hang), W5 TLS 1.2-only
wss handshake + echo + close, W6 stranger root (error + close 1006),
W7 wrong-name cert (error + close 1006). All pages served over HTTPS
from the o188 site (good chain on 18801/18804; W6/W7 pages live on
18801 but open wss:// to the bad-cert ports 18802/18803).
Also reports [STK] hwm max and halt-signature count. Verdict: RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o188-run4-state")  # o188: run3 21/22, W4b timing marginality; re-run unchanged to distinguish flake from systematic failure
SITE = os.path.expanduser("~/workspace/.scratch-o61/o188-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting"]

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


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


def seat_click(mon, x, y):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


class Boot:
    def __init__(self, name, disk):
        self.name = name
        self.dir = os.path.join(BASE, name)
        os.makedirs(self.dir)
        self.log = f"{self.dir}/serial.log"
        self.sock1 = f"{self.dir}/mon1.sock"
        self.sock2 = f"{self.dir}/mon2.sock"
        self.disk = disk
        os.environ["LONGOS_QEMU_LOG_DIR"] = self.dir
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd",
                               f"{self.dir}/vars.fd"])
        self.p = subprocess.Popen(
            ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
             "-smp", "4", "-cpu", "max", "-m", "1024",
             "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
             "-drive", f"if=pflash,format=raw,file={self.dir}/vars.fd",
             "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
             "-drive", f"if=none,id=d1,format=raw,file={self.disk}",
             "-device", "nvme,serial=LONGOSO188,id=nv0",
             "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
             "-device", "virtio-gpu-pci",
             "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
             "-netdev", "user,id=n0",
             "-device", "ich9-usb-uhci1,id=uhci1",
             "-device", "usb-hub,bus=uhci1.0,port=1",
             "-device", "usb-kbd,bus=uhci1.0,port=1.1",
             "-device", "usb-mouse,bus=uhci1.0,port=1.2",
             "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
             "-monitor", f"unix:{self.sock1},server=on,wait=off",
             "-monitor", f"unix:{self.sock2},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.mon = Mon(self.sock1)

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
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

    def type_text(self, text, pace=0.30):
        for ch in text:
            self.mon.key(key_of(ch))
            time.sleep(pace)

    def open_browser(self):
        ok = self.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
        print(f"{self.name} boot READY:", ok, flush=True)
        if not ok:
            return False
        time.sleep(5)
        self.mon.click(640, 400)
        print(f"{self.name} unlock:", self.wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        self.mon.click(400, 500)
        time.sleep(1.5)
        self.type_text("gui browser\n")
        ok = self.wait_for("[BROWSE] open", 30)
        if not ok:
            print(f"{self.name} browser open retry", flush=True)
            self.mon.click(400, 500)
            time.sleep(1.5)
            self.type_text("gui browser\n")
            ok = self.wait_for("[BROWSE] open", 30)
        print(f"{self.name} browser open:", ok, flush=True)
        time.sleep(2)
        return ok

    def nav(self, url, budget=90):
        m = len(self.serial())
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        import urllib.parse
        path = urllib.parse.urlparse(url).path
        got = path in requests_log()
        print(f"{self.name} nav {path}: loaded={ok} fetched={got}", flush=True)
        return ok and got

    def stop(self):
        try:
            self.p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            self.p.kill()
        except Exception:
            pass
        try:
            self.p.wait(timeout=10)
        except Exception:
            pass


def requests_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


def beacons(test):
    return [l for l in requests_log().splitlines()
            if l.startswith("BEACON") and f"test={test} " in l]


def wait_beacon(test, timeout=90):
    t0 = time.time()
    n0 = len(beacons(test))
    while time.time() - t0 < timeout:
        b = beacons(test)
        if len(b) > n0:
            return b[-1]
        time.sleep(0.5)
    return beacons(test)[-1] if beacons(test) else "none"


def halt_count(text):
    n = 0
    for pat in HALT_RES:
        n += len(re.findall(pat, text))
    return n


def stk_max(text):
    mx = 0
    for m in re.finditer(r"\[STK\] hwm tid1=0*([0-9a-fA-F]+)", text):
        try:
            mx = max(mx, int(m.group(1), 16))
        except ValueError:
            pass
    return mx


def main():
    checks = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL)
    time.sleep(1)
    # preflight: the site must answer before the guest boots (o175 lesson)
    pre = subprocess.run(["curl", "-sk", "-m", "5",
                          "https://127.0.0.1:18801/notws"],
                         capture_output=True, text=True)
    print("site preflight 18801 /notws:", pre.stdout.strip()[:40], flush=True)
    if "plain http" not in pre.stdout:
        raise SystemExit("site preflight 18801 failed")
    pre4 = subprocess.run(["curl", "-sk", "-m", "5",
                           "https://127.0.0.1:18804/notws"],
                          capture_output=True, text=True)
    print("site preflight 18804 /notws:", pre4.stdout.strip()[:40], flush=True)
    if "plain http" not in pre4.stdout:
        raise SystemExit("site preflight 18804 failed")
    probe = subprocess.run(["python3", os.path.join(SITE, "probe.py")],
                           capture_output=True, text=True)
    print(probe.stdout, flush=True)
    if probe.returncode != 0:
        raise SystemExit("site wss probe failed")
    B = "https://10.0.2.2:18801"
    B4 = "https://10.0.2.2:18804"
    try:
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            # W1 handshake + text/binary echo + close
            checks.append(b1.nav(f"{B}/w1.html"))
            w1 = wait_beacon("w1", 90)
            print("W1 beacon:", w1, flush=True)
            checks.append("open=yes" in w1 and "text=ok" in w1 and "bin=ok" in w1
                          and "close=1000_clean=true" in w1 and "rs=3" in w1)
            # W2 70 KiB frame + timers
            checks.append(b1.nav(f"{B}/w2.html"))
            w2 = wait_beacon("w2", 180)
            print("W2 beacon:", w2, flush=True)
            m = re.search(r"len=(\d+)_sum=(\d+)_ticks=(\d+)_rs=(\d+)", w2)
            checks.append(bool(m) and m.group(1) == "70000"
                          and m.group(2) == str(70000 * 65)
                          and int(m.group(3)) >= 2 and m.group(4) == "1")
            # W3 fragments
            checks.append(b1.nav(f"{B}/w3.html"))
            w3 = wait_beacon("w3", 90)
            print("W3 beacon:", w3, flush=True)
            checks.append("frag=ok" in w3 and "echo=ok" in w3 and "rs=1" in w3)
            # W3b ping/pong (server-side PONG-OK + echo after ping)
            checks.append(b1.nav(f"{B}/w3ping.html"))
            w3p = wait_beacon("w3ping", 90)
            print("W3ping beacon:", w3p, flush=True)
            checks.append("echo=ok" in w3p and "rs=1" in w3p)
            log = requests_log()
            print("server PONG-OK:", "WS-PONG OK /ping" in log, flush=True)
            checks.append("WS-PONG OK /ping" in log)
            # W4 concurrency + 5th throw
            checks.append(b1.nav(f"{B}/w4.html"))
            w4 = wait_beacon("w4", 90)
            print("W4 beacon:", w4, flush=True)
            checks.append("open=4" in w4 and "throw=yes" in w4)
            # W4b handshake failure (non-101)
            checks.append(b1.nav(f"{B}/w4b.html"))
            w4b = wait_beacon("w4b", 90)
            print("W4b beacon:", w4b, flush=True)
            checks.append("err=yes" in w4b and "close=1006" in w4b and "rs=3" in w4b)
            # W5 TLS 1.2-only wss handshake + echo + close
            checks.append(b1.nav(f"{B4}/w5.html"))
            w5 = wait_beacon("w5", 90)
            print("W5 beacon:", w5, flush=True)
            checks.append("open=yes" in w5 and "text=ok" in w5
                          and "close=1000_clean=true" in w5 and "rs=3" in w5)
            # W6 stranger root (fail-closed: error + close 1006)
            checks.append(b1.nav(f"{B}/w6.html"))
            w6 = wait_beacon("w6", 90)
            print("W6 beacon:", w6, flush=True)
            checks.append("err=yes" in w6 and "close=1006" in w6 and "rs=3" in w6)
            # W7 wrong-name cert (fail-closed: error + close 1006)
            checks.append(b1.nav(f"{B}/w7.html"))
            w7 = wait_beacon("w7", 90)
            print("W7 beacon:", w7, flush=True)
            checks.append("err=yes" in w7 and "close=1006" in w7 and "rs=3" in w7)
            s1 = b1.serial()
            print(f"B1 STK max: 0x{stk_max(s1):x}", flush=True)
            hc = halt_count(s1)
            print("halt signatures:", hc, flush=True)
            checks.append(hc == 0)
            # server-side close handshake evidence (W1)
            print("server CLOSE-1000:", "WS-CLOSE /echo code=1000 reason=bye" in requests_log(), flush=True)
            checks.append("WS-CLOSE /echo code=1000 reason=bye" in requests_log())
        finally:
            b1.stop()

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
