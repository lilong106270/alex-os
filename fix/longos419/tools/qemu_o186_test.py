#!/usr/bin/env python3
"""o186: file upload.
Modes:
  up-form : fresh disk; fixtures /HELLO.TXT (small) and /BIG.BIN
            (300 KiB) are written into the ext2 partition before boot.
            boot1: /upload.html form, four rounds in one boot —
            A small file (click file field, type /HELLO.TXT, submit,
            beacon echoes sha/size), B big file /BIG.BIN (300 KiB,
            streaming), C empty file field (submit, no file part),
            D nonexistent file (/NOPE.TXT: no submit + serial
            "[BROWSE] upload: file not found").
  up-fd   : fresh disk, no fixtures. boot1: /upfd.html (fetch FormData:
            text + text Blob + 256 KiB Blob + 1024 B binary TypedArray
            Blob, then a raw Blob body POST to /raw) and /upxhr.html
            (async XHR FormData + sync XHR FormData). Beacons carry
            server-reported sizes/shas; the harness compares them
            against host-computed expectations.
Click calibration: the upload form is stacked (file field first,
title second, submit third), h1 above. The browser window's origin
is about screen (110,70): a screen click (200,160) lands at window
(90,90) on the file-field line (li=2). Page lines are ~15 px tall:
run1's submit guess (90,235) landed off-window and focused the
terminal; run2's (300,220) landed at window (190,150) = li=6.
Two probe points (li=2 at window y=90, li=6 at window y=150)
interpolate the submit line (li=4) to window y=120, i.e. screen
(300,190), past the text, where the line_link fallback fires submit.
(run1 used (90,235): window (-20,165), off the browser window, and
the click focused the terminal instead — every later nav typed into
the terminal shell. nav() now counts fetches so a repeat path cannot
pass vacuously.)
Verdict: RESULT: n/n.
"""
import hashlib
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = sys.argv[1] if len(sys.argv) > 1 else "up-form"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o186-{MODE}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o186-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting"]
# NOTE: the ~110-line [FAULT] vec=0000000E storm right after boot is a known
# benign phenomenon; it is NOT counted here.

FILE_CLICK = (200, 160)
SUBMIT_CLICK = (300, 190)

HELLO = b"hello upload\n" + bytes((i * 13 + 5) % 256 for i in range(512))
BIG = bytes((i * 7 + 3) % 256 for i in range(307200))
EXP = {
    "HELLO.TXT": (len(HELLO), hashlib.sha256(HELLO).hexdigest()),
    "BIG.BIN": (len(BIG), hashlib.sha256(BIG).hexdigest()),
    "big": (262144, hashlib.sha256(b"B" * 262144).hexdigest()),
    "bin": (1024, hashlib.sha256(bytes((i * 7) % 256 for i in range(1024))).hexdigest()),
    "raw": (16, hashlib.sha256(b"raw-blob-body-42").hexdigest()),
    "note-fd": (13, hashlib.sha256(b"blob-text-123").hexdigest()),
    "note-xhr": (10, hashlib.sha256(b"xhr-blob-7").hexdigest()),
    "note-sync": (11, hashlib.sha256(b"sync-blob-3").hexdigest()),
}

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
             "-device", "nvme,serial=LONGOSO186,id=nv0",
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
        self.server = None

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

    def nav(self, url, budget=60):
        m = len(self.serial())
        path = url.split("18601", 1)[1]
        before = requests_log().count(path)
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        # count-based: the same path may already be in the log from an
        # earlier round, so only a NEW fetch counts.
        got = requests_log().count(path) > before
        print(f"{self.name} nav {path}: loaded={ok} fetched={got}", flush=True)
        return ok and got

    def click_lines(self, since):
        return [l for l in self.serial()[since:].splitlines()
                if l.startswith("[CLICK]")]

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


def wait_beacon(test, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if beacons(test):
            return True
        time.sleep(1)
    return False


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


def part_file(disk):
    pf = disk + ".part"
    if os.path.exists(pf):
        os.remove(pf)
    subprocess.check_call(["dd", f"if={disk}", f"of={pf}", "bs=512",
                           "skip=2048", "status=none"])
    return pf


def part_writeback(disk):
    pf = disk + ".part"
    subprocess.check_call(["dd", f"if={pf}", f"of={disk}", "bs=512",
                           "seek=2048", "conv=notrunc", "status=none"])


def write_fixture(disk, host_path, guest_path):
    pf = part_file(disk)
    r = subprocess.run(["debugfs", "-w", "-R",
                        f"write {host_path} {guest_path}", pf],
                       capture_output=True, text=True)
    print(f"fixture {guest_path}: rc={r.returncode}", flush=True)
    part_writeback(disk)


def parse_upform(beacon_line):
    """'... result=title_X_file_Y_size_N_sha_H' -> dict."""
    m = re.search(r"result=(.*)$", beacon_line or "")
    out = {}
    if not m:
        return out
    r = m.group(1)
    mm = re.match(r"title_(.*)_file_(.*)_size_(\d+)_sha_([0-9a-f-]+)$", r)
    if mm:
        out = {"title": mm.group(1), "file": mm.group(2),
               "size": int(mm.group(3)), "sha": mm.group(4)}
    return out


def main():
    checks = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL)
    time.sleep(1)
    B = "http://10.0.2.2:18601"
    try:
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        if MODE == "up-form":
            with open("/tmp/o186-hello.txt", "wb") as f:
                f.write(HELLO)
            with open("/tmp/o186-big.bin", "wb") as f:
                f.write(BIG)
            write_fixture(disk, "/tmp/o186-hello.txt", "/HELLO.TXT")
            write_fixture(disk, "/tmp/o186-big.bin", "/BIG.BIN")
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                # Round A: small file.
                m = len(b1.serial())
                print("A nav /upload.html:", b1.nav(f"{B}/upload.html"), flush=True)
                seat_click(b1.mon, *FILE_CLICK)
                print("A click file field lines:", b1.click_lines(m), flush=True)
                checks.append("[BROWSE] edit file field" in b1.serial()[m:])
                b1.type_text("/HELLO.TXT\n")
                time.sleep(1)
                m2 = len(b1.serial())
                seat_click(b1.mon, *SUBMIT_CLICK)
                print("A click submit lines:", b1.click_lines(m2), flush=True)
                checks.append(wait_beacon("upform", 120))
                bl = beacons("upform")
                print("A beacon upform:", bl[-1] if bl else "none", flush=True)
                d = parse_upform(bl[-1] if bl else "")
                exp_size, exp_sha = EXP["HELLO.TXT"]
                checks.append(d.get("title") == "hello-form"
                              and d.get("file") == "HELLO.TXT"
                              and d.get("size") == exp_size
                              and d.get("sha") == exp_sha)
                # Round B: big file (300 KiB streaming).
                print("B nav /upload.html:", b1.nav(f"{B}/upload.html"), flush=True)
                m = len(b1.serial())
                seat_click(b1.mon, *FILE_CLICK)
                print("B click file field lines:", b1.click_lines(m), flush=True)
                checks.append("[BROWSE] edit file field" in b1.serial()[m:])
                b1.type_text("/BIG.BIN\n")
                time.sleep(1)
                seat_click(b1.mon, *SUBMIT_CLICK)
                checks.append(wait_beacon("upform", 240))
                bl = beacons("upform")
                print("B beacon upform:", bl[-1] if bl else "none", flush=True)
                d = parse_upform(bl[-1] if bl else "")
                exp_size, exp_sha = EXP["BIG.BIN"]
                checks.append(d.get("title") == "hello-form"
                              and d.get("file") == "BIG.BIN"
                              and d.get("size") == exp_size
                              and d.get("sha") == exp_sha)
                # Round C: empty file field (no part).
                print("C nav /upload.html:", b1.nav(f"{B}/upload.html"), flush=True)
                seat_click(b1.mon, *SUBMIT_CLICK)
                checks.append(wait_beacon("upform", 120))
                bl = beacons("upform")
                print("C beacon upform:", bl[-1] if bl else "none", flush=True)
                d = parse_upform(bl[-1] if bl else "")
                checks.append(d.get("file") == "none" and d.get("size") == 0)
                # Round D: nonexistent file (no submit).
                print("D nav /upload.html:", b1.nav(f"{B}/upload.html"), flush=True)
                m = len(b1.serial())
                seat_click(b1.mon, *FILE_CLICK)
                checks.append("[BROWSE] edit file field" in b1.serial()[m:])
                b1.type_text("/NOPE.TXT\n")
                time.sleep(1)
                up_before = requests_log().count("UPLOAD /upload ")
                seat_click(b1.mon, *SUBMIT_CLICK)
                time.sleep(5)
                s = b1.serial()
                print("D not-found line:",
                      "[BROWSE] upload: file not found /NOPE.TXT" in s, flush=True)
                checks.append("[BROWSE] upload: file not found /NOPE.TXT" in s)
                up_after = requests_log().count("UPLOAD /upload ")
                print("D uploads before/after:", up_before, up_after, flush=True)
                checks.append(up_after == up_before)
                s1 = b1.serial()
                st = stk_max(s1)
                print(f"B1 STK max: 0x{st:x}", flush=True)
                checks.append(st < 0x18000)
                hc = halt_count(s1)
                print("halt signatures:", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b1.stop()

        elif MODE == "up-fd":
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                print("nav /upfd.html:", b1.nav(f"{B}/upfd.html"), flush=True)
                checks.append(wait_beacon("upfd", 240))
                bl = beacons("upfd")
                print("beacon upfd:", bl[-1] if bl else "none", flush=True)
                r = bl[-1] if bl else ""
                rl = requests_log()
                ok = ("_pass" in r
                      and f"title_hello-fd" in r
                      and f"note_size_{EXP['note-fd'][0]}" in r
                      and f"big_size_{EXP['big'][0]}" in r
                      and f"bin_size_{EXP['bin'][0]}" in r
                      and f"raw_size_{EXP['raw'][0]}" in r
                      # full shas are verified from the server log: the
                      # beacon itself is kept short (see site server.py).
                      and f"note:{EXP['note-fd'][0]}:{EXP['note-fd'][1]}" in rl
                      and f"big:{EXP['big'][0]}:{EXP['big'][1]}" in rl
                      and f"bin:{EXP['bin'][0]}:{EXP['bin'][1]}" in rl
                      and f"RAW size={EXP['raw'][0]} sha={EXP['raw'][1]}" in rl)
                checks.append(ok)
                print("nav /upxhr.html:", b1.nav(f"{B}/upxhr.html"), flush=True)
                checks.append(wait_beacon("upxhr", 180))
                bl = beacons("upxhr")
                print("beacon upxhr:", bl[-1] if bl else "none", flush=True)
                r = bl[-1] if bl else ""
                ok = ("_pass" in r
                      and f"title_hello-xhr" in r
                      and f"note_size_{EXP['note-xhr'][0]}_note_sha_{EXP['note-xhr'][1]}" in r
                      and f"sync_title_hello-sync" in r
                      and f"sync_note_size_{EXP['note-sync'][0]}_sync_note_sha_{EXP['note-sync'][1]}" in r)
                checks.append(ok)
                s1 = b1.serial()
                st = stk_max(s1)
                print(f"B1 STK max: 0x{st:x}", flush=True)
                checks.append(st < 0x18000)
                hc = halt_count(s1)
                print("halt signatures:", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b1.stop()

        else:
            raise SystemExit(f"unknown mode {MODE}")

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
