"""o233 guest smoke (streaming G4): the MSE minimal subset in the
guest browser. A test page (served by this harness) creates a
MediaSource, attaches it to a <video> via URL.createObjectURL,
addSourceBuffer()s an AVC+AAC mp4 buffer, and appendBuffer()s the
init segment + two media chunks of the SVT-AV1 sample d_av1.m4s (sliced
host-side at parser-verified boundaries). The page reports each
step with print() (-> serial [JS] lines); the harness cross-checks
the kernel-side [MSE] segment sample totals against the host
fmp4dump of the same file. Dev-self-test口径 (TCG); acceptance is
the spare-host KVM rerun, booked separately."""

import functools
import http.server
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SCRATCH = os.path.expanduser("~/workspace/.scratch-o61/streaming-fmp4")
SAMPLE = os.path.join(SCRATCH, "samples", "d_av1.m4s")
BASE = os.path.expanduser("~/workspace/.scratch-o61/o233-state")
PORT = 23301
B = f"http://10.0.2.2:{PORT}"
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]

checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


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
    def __init__(self, disk):
        self.dir = os.path.join(BASE, "boot1")
        os.makedirs(self.dir)
        self.log = f"{self.dir}/serial.log"
        self.sock = f"{self.dir}/mon.sock"
        os.environ["LONGOS_QEMU_LOG_DIR"] = self.dir
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd",
                               f"{self.dir}/vars.fd"])
        self.p = subprocess.Popen(
            ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
             "-smp", "4", "-cpu", "max", "-m", "1024",
             "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
             "-drive", f"if=pflash,format=raw,file={self.dir}/vars.fd",
             "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
             "-drive", f"if=none,id=d1,format=raw,file={disk}",
             "-device", "nvme,serial=LONGOSO233,id=nv0",
             "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
             "-device", "virtio-gpu-pci",
             "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
             "-netdev", "user,id=n0",
             "-device", "ich9-usb-uhci1,id=uhci1",
             "-device", "usb-hub,bus=uhci1.0,port=1",
             "-device", "usb-kbd,bus=uhci1.0,port=1.1",
             "-device", "usb-mouse,bus=uhci1.0,port=1.2",
             "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
             "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.mon = Mon(self.sock)

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0):
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

    def type_text(self, text, pace=0.30):
        for ch in text:
            self.mon.key(key_of(ch))
            time.sleep(pace)

    def to_shell(self):
        ok = self.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
        print("boot READY:", ok, flush=True)
        if not ok:
            return False
        time.sleep(5)
        self.mon.click(640, 400)
        print("unlock:", self.wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        self.mon.click(400, 500)
        time.sleep(1.5)
        return True

    def open_browser(self):
        if not self.to_shell():
            return False
        self.type_text("gui browser\n")
        ok = self.wait_for("[BROWSE] open", 30)
        if not ok:
            print("browser open retry", flush=True)
            self.mon.click(400, 500)
            time.sleep(1.5)
            self.type_text("gui browser\n")
            ok = self.wait_for("[BROWSE] open", 30)
        print("browser open:", ok, flush=True)
        time.sleep(2)
        return ok

    def nav_fire(self, url, needle, budget=120):
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for(needle, budget, m)
            print(f"nav_fire {url}: {needle!r} -> {ok} attempt={attempt}", flush=True)
            if ok:
                return True
        return False

    def stop(self):
        self.mon.cmd("quit", 0.5)
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.terminate()
            try:
                self.p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.p.kill()


def host_expected():
    """fmp4dump aggregates for d_av1.m4s + the byte boundaries the page
    appends at: init_len, first-segment length, and the buffered-range
    expectations (seconds) for chunk 1 and the whole file."""
    subprocess.check_call(["gcc", "-O1", "-Wall", "-I", os.path.join(ROOT, "src"),
                           "-o", f"{BASE}/fmp4dump",
                           os.path.join(HERE, "fmp4dump.c"),
                           os.path.join(ROOT, "src", "fmp4.c")])
    out = subprocess.check_output([f"{BASE}/fmp4dump", SAMPLE, "--seg-detail"]).decode()
    exp = {"ts": {}, "seg_at": [], "samples": 0}
    cur_seg = -1
    seg_end1 = 0.0
    total_end = 0.0
    for line in out.splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "INIT":
            kv = dict(x.split("=", 1) for x in p[1:] if "=" in x)
            exp["init_len"] = int(kv["init_len"])
        elif p[0] == "TRACK":
            kv = dict(x.split("=", 1) for x in p[2:] if "=" in x)
            exp["ts"][int(p[1])] = int(kv["ts"])
        elif p[0] == "SEG":
            kv = dict(x.split("=", 1) for x in p[1:] if "=" in x)
            exp["seg_at"].append(int(kv["at"]))
            cur_seg += 1
        elif p[0] == "S":
            kv = dict(x.split("=", 1) for x in p[2:] if "=" in x)
            t = int(p[1][1:])
            end = (int(kv["pts"]) + int(kv["dur"])) / exp["ts"][t]
            if cur_seg == 0 and end > seg_end1:
                seg_end1 = end
            if end > total_end:
                total_end = end
            exp["samples"] += 1
    exp["seg1_len"] = exp["seg_at"][1] - exp["seg_at"][0]
    exp["seg1_end"] = seg_end1
    exp["total_end"] = total_end
    return exp


PAGE_TMPL = os.path.join(SCRATCH, "o233_page.html")


def stage_site(exp):
    site = os.path.join(BASE, "site")
    os.makedirs(site)
    data = open(SAMPLE, "rb").read()
    il, s1l = exp["init_len"], exp["seg1_len"]
    open(os.path.join(site, "init.m4s"), "wb").write(data[:il])
    open(os.path.join(site, "seg1.m4s"), "wb").write(data[il:il + s1l])
    open(os.path.join(site, "seg2.m4s"), "wb").write(data[il + s1l:])
    page = open(PAGE_TMPL).read()
    page = page.replace("__EXP_END__", f"{exp['total_end']:.3f}")
    open(os.path.join(site, "t.html"), "w").write(page)
    return site


def main():
    if os.path.isdir(BASE):
        shutil.rmtree(BASE)
    os.makedirs(BASE)
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    exp = host_expected()
    print(f"host expected: {exp}", flush=True)
    site = stage_site(exp)
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=site)
    httpd = http.server.ThreadingHTTPServer(("0.0.0.0", PORT), handler)
    th = threading.Thread(target=httpd.serve_forever, daemon=True)
    th.start()
    pre = subprocess.run(["curl", "-s", "-m", "5", f"http://127.0.0.1:{PORT}/t.html"],
                         capture_output=True, text=True)
    check("SITE_PREFLIGHT", "P233" in pre.stdout)
    try:
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
             "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        b = Boot(f"{BASE}/ext2-data.raw")
        try:
            check("BROWSER", b.open_browser())
            check("PAGE_DONE", b.nav_fire(f"{B}/t.html", "P233 DONE", 240))
            # G5 (checkpoint §11.4): with a presentation attached,
            # [AV1] final is deferred until the presentation clock
            # drains the queued samples — same line, later moment.
            # The assertion values below are unchanged.
            check("AV1_FINAL_WAIT", b.wait_for("[AV1] final", 600))
            s = b.serial()
            names = ["HAVE_MS", "SUPPORT_AV1", "SUPPORT_AVC", "SUPPORT_HEVC",
                     "RS_CLOSED", "BLOB_URL", "SOURCEOPEN_PROP", "RS_OPEN",
                     "ADDSB", "UPDATING", "INIT_UPDATEEND", "BUFFERED_EMPTY",
                     "SEG1_UPDATEEND", "BUFFERED_1", "SEG2_UPDATEEND",
                     "RANGE_END", "EOS_RS", "DURATION"]
            for nm in names:
                check(f"PAGE_{nm}", f"P233 {nm} OK" in s)  # fix26 judge: [JS] prefix dropped (serial splicing w/ [VGPU] flush; o164 precedent)
            check("PAGE_FAILS0", "P233 DONE fails=0" in s)
            tot = sum(int(m.group(1), 16)
                      for m in re.finditer(r"\[MSE\] seg samples=([0-9a-fA-F]+)", s))
            check("MSE_SAMPLES", tot == exp["samples"])
            check("MSE_NO_PARSE_ERR", "[MSE] parse error" not in s)
            check("AV1_OPEN", "[AV1] open ok" in s)
            check("AV1_NO_FEED_ERR", "[AV1] feed error" not in s
                  and "[AV1] open failed" not in s)
            check("AV1_FINAL", re.search(
                r"\[AV1\] final frames=00000064 "
                r"digest=94261a47952cce5a 00000140x000000f0", s, re.I) is not None)
            check("NO_HALT", not any(re.search(h, s) for h in HALT_RES))
        finally:
            b.stop()
    finally:
        httpd.shutdown()
    print(f"O233 RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
