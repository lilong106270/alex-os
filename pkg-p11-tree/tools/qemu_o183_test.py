#!/usr/bin/env python3
"""o183: HTTP cache (memory 4 MiB / 32 entries, max-age, ETag 304).
Boot1 (fresh disk):
  C1 max-age hit (fetch x2, server count 1, [CACHE] hit in serial)
  C2 expire + 304 revalidation (count 2, [CACHE] 304, 4th fetch hits again)
  C3 no-store (count 2)
  C4 POST not cached (count 2)
  C5 non-200 not cached (count 2, status 404 both times)
  C6 Set-Cookie response not cached (count 2, cookie carried on 2nd req)
  C7 page-load caching, sync path (nav x2, server count 1)
  C8 capacity LRU (33 distinct URLs, then cap00/cap01 miss, cap32 hit)
  C9 XHR through cache (count 1)
  C10 size cap (300 KiB not stored, count 2; 200 KiB stored, count 1)
Boot2 (same disk): cache is memory-only, so /res-maxage is a miss
after reboot (server count 1 -> 2).
Also reports [STK] hwm max per boot and halt-signature count.
Verdict: RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o183-run2-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o183-site")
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
             "-device", "nvme,serial=LONGOSO183,id=nv0",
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
        path = url.split("18301", 1)[1]
        got = path in requests_log()
        print(f"{self.name} nav {path}: loaded={ok} fetched={got}", flush=True)
        return ok and got

    def nav_nolog(self, url, budget=90):
        """Navigate without requiring the server to have seen the path
        (used for the 2nd load of a cached page)."""
        m = len(self.serial())
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        print(f"{self.name} nav-nolog {url.split('18301', 1)[1]}: loaded={ok}", flush=True)
        return ok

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


def wait_beacon(test, timeout=120):
    t0 = time.time()
    n0 = len(beacons(test))
    while time.time() - t0 < timeout:
        b = beacons(test)
        if len(b) > n0:
            return b[-1]
        time.sleep(0.5)
    return beacons(test)[-1] if beacons(test) else "none"


def req_count(path):
    """Last server-side count for an exact path, or -1."""
    n = -1
    for l in requests_log().splitlines():
        m = re.match(r"REQ \S+ (\S+) count=(\d+)", l)
        if m and m.group(1) == path:
            n = int(m.group(2))
    return n


def req_lines(path):
    return [l for l in requests_log().splitlines()
            if re.match(r"REQ \S+ " + re.escape(path) + r" ", l)]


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
    pre = subprocess.run(["curl", "-s", "-m", "5",
                          "http://127.0.0.1:18301/ping"],
                         capture_output=True, text=True)
    print("site preflight /ping:", pre.stdout.strip(), flush=True)
    if "pong" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:18301"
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
            # C1 max-age hit
            checks.append(b1.nav(f"{B}/c1.html"))
            c1 = wait_beacon("c1", 120)
            print("C1 beacon:", c1, flush=True)
            print("C1 count /res-maxage:", req_count("/res-maxage"), flush=True)
            checks.append("b1=maxage-ok_b2=maxage-ok" in c1
                          and req_count("/res-maxage") == 1)
            # C2 expire + 304
            checks.append(b1.nav(f"{B}/c2.html"))
            c2 = wait_beacon("c2", 120)
            print("C2 beacon:", c2, flush=True)
            print("C2 count /res-expire:", req_count("/res-expire"), flush=True)
            checks.append("b1=expire-ok_b2=expire-ok_b3=expire-ok_b4=expire-ok" in c2
                          and req_count("/res-expire") == 2)
            # C3 no-store
            checks.append(b1.nav(f"{B}/c3.html"))
            c3 = wait_beacon("c3", 120)
            print("C3 beacon:", c3, flush=True)
            print("C3 count /res-nostore:", req_count("/res-nostore"), flush=True)
            checks.append("done_b=nostore-ok" in c3
                          and req_count("/res-nostore") == 2)
            # C4 POST not cached
            checks.append(b1.nav(f"{B}/c4.html"))
            c4 = wait_beacon("c4", 120)
            print("C4 beacon:", c4, flush=True)
            print("C4 count POST /echo:", req_count("/echo"), flush=True)
            checks.append("done_b=" in c4 and req_count("/echo") == 2)
            # C5 non-200 not cached
            checks.append(b1.nav(f"{B}/c5.html"))
            c5 = wait_beacon("c5", 120)
            print("C5 beacon:", c5, flush=True)
            print("C5 count /res-404:", req_count("/res-404"), flush=True)
            checks.append("s1=404_s2=404" in c5
                          and req_count("/res-404") == 2)
            # C6 Set-Cookie not cached (+ cookie carried on 2nd req)
            checks.append(b1.nav(f"{B}/c6.html"))
            c6 = wait_beacon("c6", 120)
            print("C6 beacon:", c6, flush=True)
            print("C6 count /res-setcookie:", req_count("/res-setcookie"), flush=True)
            lines6 = req_lines("/res-setcookie")
            print("C6 2nd req line:", lines6[-1] if len(lines6) > 1 else "none", flush=True)
            checks.append("done_b=setcookie-ok" in c6
                          and req_count("/res-setcookie") == 2
                          and len(lines6) > 1 and "o183cg=1" in lines6[-1])
            # C7 page-load caching (sync path): nav twice, count stays 1
            checks.append(b1.nav(f"{B}/page-cache.html"))
            checks.append(b1.nav_nolog(f"{B}/page-cache.html"))
            print("C7 count /page-cache.html:", req_count("/page-cache.html"), flush=True)
            checks.append(req_count("/page-cache.html") == 1)
            # C8 capacity LRU
            checks.append(b1.nav(f"{B}/c8.html"))
            c8 = wait_beacon("c8", 300)
            print("C8 beacon:", c8, flush=True)
            print("C8 counts cap00/cap01/cap32:",
                  req_count("/cap00"), req_count("/cap01"), req_count("/cap32"), flush=True)
            checks.append("result=done" in c8
                          and req_count("/cap00") == 2
                          and req_count("/cap01") == 2
                          and req_count("/cap32") == 1)
            # C9 XHR through cache (note: C8 evicted /res-maxage, so the
            # first XHR refetches once, the second must hit: delta == 1)
            pre_c9 = req_count("/res-maxage")
            checks.append(b1.nav(f"{B}/c9.html"))
            c9 = wait_beacon("c9", 120)
            print("C9 beacon:", c9, flush=True)
            print("C9 count /res-maxage:", req_count("/res-maxage"),
                  "(was", pre_c9, ")", flush=True)
            checks.append("s1=200_s2=200_b1=maxage-ok_b2=maxage-ok" in c9
                          and req_count("/res-maxage") == pre_c9 + 1)
            # C10 size cap
            checks.append(b1.nav(f"{B}/c10.html"))
            c10 = wait_beacon("c10", 300)
            print("C10 beacon:", c10, flush=True)
            print("C10 counts /res-big /res-mid:",
                  req_count("/res-big"), req_count("/res-mid"), flush=True)
            checks.append("big=307200,307200_mid=204800,204800" in c10
                          and req_count("/res-big") == 2
                          and req_count("/res-mid") == 1)
            s1 = b1.serial()
            print(f"B1 STK max: 0x{stk_max(s1):x}", flush=True)
            print("B1 [CACHE] hit lines:", s1.count("[CACHE] hit"), flush=True)
            print("B1 [CACHE] 304 lines:", s1.count("[CACHE] 304"), flush=True)
            checks.append("[CACHE] hit" in s1 and "[CACHE] 304" in s1)
            checks.append(stk_max(s1) < 0x18000)
        finally:
            b1.stop()

        pre2 = req_count("/res-maxage")
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{B}/c-boot2.html"))
            cb = wait_beacon("cboot2", 120)
            print("boot2 beacon:", cb, flush=True)
            print("boot2 count /res-maxage:", req_count("/res-maxage"),
                  "(was", pre2, ")", flush=True)
            checks.append("b=maxage-ok" in cb
                          and req_count("/res-maxage") == pre2 + 1)
            s2 = b2.serial()
            print(f"B2 STK max: 0x{stk_max(s2):x}", flush=True)
            hc = halt_count(s1) + halt_count(s2)
            print("halt signatures (both boots):", hc, flush=True)
            checks.append(hc == 0)
            checks.append(stk_max(s2) < 0x18000)
        finally:
            b2.stop()

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
