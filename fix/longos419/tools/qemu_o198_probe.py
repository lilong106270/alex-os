#!/usr/bin/env python3
"""o198 probe: calibrate about:bookmarks row -> click-y mapping.
Boot fresh disk, star-add p01/p02/p03, open about:bookmarks, then click
at candidate y values and print the [CLICK] li/best lines observed.
Predicted layout (same <p> shape as o197 history page, h1 lines 0-1):
  line 2 = newest open, line 4 = newest delete,
  line 6 = 2nd open, line 8 = 2nd delete, line 10 = 3rd open ...
  y = 160 + (line-2)*15.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o198-probe-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o197-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
        self.cmd_fail = 0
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
            self.cmd_fail += 1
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
             "-device", "nvme,serial=LONGOSO198,id=nv0",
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
                return fh.read().decode("utf-8", "replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0):
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

    def alive(self):
        return self.p.poll() is None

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
        path = url.split("19701", 1)[1]
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            print(f"{self.name} nav {path} try{attempt}: loaded={ok}", flush=True)
            if ok:
                return True
            time.sleep(2)
        return False

    def nav_bkm(self, expect_n, budget=60):
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text("about:bookmarks\n")
            ok = self.wait_for("[BKM] show n=", budget, m)
            time.sleep(2)
            n = bkm_show_n(self.serial()[m:])
            print(f"{self.name} bkm try{attempt}: shown={ok} n={n} want={expect_n}", flush=True)
            if ok and n == expect_n:
                return True
            time.sleep(2)
        return False

    def star(self, budget=30):
        """Click the toolbar star; True iff a [BKM] add/del line follows."""
        m = len(self.serial())
        seat_click(self.mon, 221, 85)
        ok = self.wait_for("[BKM] add n=", budget, m) or \
            self.wait_for("[BKM] del n=", budget, m)
        time.sleep(1)
        print(f"{self.name} star: {ok}", flush=True)
        return ok

    def click_probe(self, x, y):
        """Click once; return the [CLICK] lines that followed."""
        m = len(self.serial())
        seat_click(self.mon, x, y)
        time.sleep(3)
        seg = self.serial()[m:]
        lines = [l for l in seg.splitlines() if "[CLICK]" in l]
        print(f"probe click ({x},{y}): {lines}", flush=True)
        return lines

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


BKM_SHOW = re.compile(r"\[BKM\] show n=([0-9a-fA-F]+)")


def bkm_show_n(text):
    m = list(BKM_SHOW.finditer(text))
    return int(m[-1].group(1), 16) if m else None


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    slog = open(os.path.join(BASE, "server.log"), "w", buffering=1)
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=slog, stderr=subprocess.STDOUT)
    time.sleep(1)
    pre = subprocess.run(["curl", "-s", "-m", "5",
                          "http://127.0.0.1:19701/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:19701"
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
            print("open:", b1.open_browser(), flush=True)
            for i in (1, 2, 3):
                print(f"nav p{i:02d}:", b1.nav(f"{B}/p{i:02d}.html"), flush=True)
                print(f"star p{i:02d}:", b1.star(), flush=True)
            print("bkm page:", b1.nav_bkm(3), flush=True)
            # open-link rows: newest (p03) line 2, 2nd (p02) line 6
            b1.click_probe(150, 160)
            print("bkm page again:", b1.nav_bkm(3), flush=True)
            b1.click_probe(150, 220)
            print("bkm page again:", b1.nav_bkm(3), flush=True)
            # delete rows: newest delete line 4 (deletes p03 -> n=2)
            b1.click_probe(150, 190)
            print("bkm page again:", b1.nav_bkm(2), flush=True)
            # now entries p02/p01; 2nd delete line 8 (deletes p01 -> n=1)
            b1.click_probe(150, 250)
            print("bkm page again:", b1.nav_bkm(1), flush=True)
            print("PROBE DONE", flush=True)
        finally:
            b1.stop()
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
