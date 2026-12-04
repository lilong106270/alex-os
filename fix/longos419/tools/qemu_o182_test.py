#!/usr/bin/env python3
"""o182: true-async fetch/XHR.
Boot1 (fresh disk): A1 async-ness (timers keep ticking during a 3s slow
fetch; fast resolves first), A2 queue (6 concurrent slow fetches -> 4 ok
+ 2 immediate "too many requests", rejects first), A3 XHR abort
(readyState 4 + status 0, later fetch still works), A4 XHR async
progress (readyState 2,3,4 + status 200 + echo-ok), A5 fetch POST +
302 redirect, A6 async callback writes cookie (Set-Cookie round trip)
+ localStorage (immediate read-back).
Boot2 (same disk): persistence read-back -- /cookie-echo present and
/ls-read182 beacon pass (proves the async-callback writes hit disk).
Also reports [STK] hwm max per boot (o181 section 7 re-check: baseline
0x15248) and halt-signature count. Verdict: RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser(os.environ.get("O182_STATE", "~/workspace/.scratch-o61/o182-run4-state"))
SITE = os.path.expanduser("~/workspace/.scratch-o61/o182-site")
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
             "-device", "nvme,serial=LONGOSO182,id=nv0",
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
        # o200 harness8: the open line carries the URL, so it cannot
        # match the previous test's beacon-page loaded line (which
        # lands after `m` and used to fake a load here).
        ok = self.wait_for("[BROWSE] open " + url, budget, m)
        if ok:
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        path = url.split("18200", 1)[1]
        # o200 harness8: poll the server log instead of a single read
        # (the GET can land just after the load line under load).
        got = False
        t0 = time.time()
        while time.time() - t0 < 15:
            if path in requests_log():
                got = True
                break
            time.sleep(1)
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
    pre = subprocess.run(["curl", "-s", "-m", "5",
                          "http://127.0.0.1:18200/fast.json"],
                         capture_output=True, text=True)
    print("site preflight fast.json:", pre.stdout.strip(), flush=True)
    if "fast-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:18200"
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
            # A1 async-ness
            checks.append(b1.nav(f"{B}/a1.html"))
            a1 = wait_beacon("a1", 90)
            print("A1 beacon:", a1, flush=True)
            m = re.search(r"ticksF=(\d+)_ticksS=(\d+)_slow=(\S+?)_fast=(\S+)", a1)
            checks.append(bool(m) and int(m.group(2)) > int(m.group(1))
                          and int(m.group(2)) >= 2
                          and m.group(3) == "ok" and m.group(4) == "ok")
            # A2 queue
            checks.append(b1.nav(f"{B}/a2.html"))
            a2 = wait_beacon("a2", 120)
            print("A2 beacon:", a2, flush=True)
            m = re.search(r"ok=(\d+)_rej=(\d+)_first=(\S+?)_reasons=(\S+)", a2)
            checks.append(bool(m) and m.group(1) == "4" and m.group(2) == "2"
                          and m.group(3) == "rej" and "too_many" in m.group(4))
            # A3 abort
            checks.append(b1.nav(f"{B}/a3.html"))
            a3 = wait_beacon("a3", 60)
            print("A3 beacon:", a3, flush=True)
            checks.append("4," in a3 and "_st=0" in a3
                          and "_after=fast-ok" in a3 and "_timeout" not in a3)
            # A4 XHR progress
            checks.append(b1.nav(f"{B}/a4.html"))
            a4 = wait_beacon("a4", 60)
            print("A4 beacon:", a4, flush=True)
            checks.append("seq=1,2,3,4," in a4 and "_st=200" in a4
                          and "echo-ok" in a4)
            # A5 fetch POST + redirect
            checks.append(b1.nav(f"{B}/a5.html"))
            a5 = wait_beacon("a5", 60)
            print("A5 beacon:", a5, flush=True)
            checks.append("result=pass" in a5)
            # A6 async callback persistence (in-boot)
            checks.append(b1.nav(f"{B}/a6.html"))
            a6 = wait_beacon("a6", 60)
            print("A6 beacon:", a6, flush=True)
            checks.append("ck=present" in a6 and "_ls=yes" in a6)
            s1 = b1.serial()
            print(f"B1 STK max: 0x{stk_max(s1):x}", flush=True)
        finally:
            b1.stop()

        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            print("B2 nav /cookie-echo:", b2.nav(f"{B}/cookie-echo"), flush=True)
            ck = [l for l in requests_log().splitlines()
                  if l.startswith("COOKIE-ECHO")]
            print("B2 cookie-echo:", ck[-1] if ck else "none", flush=True)
            checks.append(bool(ck) and "present=True" in ck[-1])
            print("B2 nav /ls-read182.html:", b2.nav(f"{B}/ls-read182.html"), flush=True)
            ls = wait_beacon("lsread182", 60)
            print("B2 beacon lsread182:", ls, flush=True)
            checks.append("result=pass" in ls)
            s2 = b2.serial()
            print(f"B2 STK max: 0x{stk_max(s2):x}", flush=True)
            hc = halt_count(s1) + halt_count(s2)
            print("halt signatures (both boots):", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b2.stop()

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
