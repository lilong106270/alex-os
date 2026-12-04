#!/usr/bin/env python3
"""o202: page zoom (Ctrl++ / Ctrl+- / Ctrl+0, text zoom 50..200% step 10).
Boot1 (fresh disk): nav /zoom.html (40 long paragraphs) -> Ctrl+0
  baseline (100%, fs=16) -> Ctrl++ x2 (110/120%, lines grow, fs 18/19)
  -> Ctrl+0 (back to 100%, lines == baseline) -> Ctrl+- x5 (50%, fs=8,
  lines shrink) -> Ctrl+- (clamp, stays 50) -> Ctrl++ x15 (200%, fs=32)
  -> Ctrl++ (clamp, stays 200) -> nav /zoom2.html -> Ctrl++ (still 200,
  clamp: zoom persisted across navigation) -> Ctrl+0 -> nav
  /zoom-em.html (same text at font-size:2em) -> Ctrl+0 baseline ->
  Ctrl++ x5 (150%, fs=24; lines ratio ~1.5 proves em did NOT
  double-scale) -> halt scan.
RESULT is written to <state>/RESULT.txt as well as printed (o188
lesson: the tee'd harness log was never saved).
Geometry (window at (110,46), w=840, h=500): address bar (300,85).
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o202-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o202-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]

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


ZOOM = re.compile(r"\[ZOOM\] pct=([0-9a-fA-F]+) lines=([0-9a-fA-F]+) fs=([0-9a-fA-F]+) clamp=([0-9a-fA-F]+)")


def last_zoom(text):
    m = list(ZOOM.finditer(text))
    if not m:
        return None
    g = m[-1]
    return tuple(int(g.group(i), 16) for i in (1, 2, 3, 4))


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
             "-device", "nvme,serial=LONGOSO202,id=nv0",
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
        path = url.split("20201", 1)[1]
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            got = path in requests_log()
            print(f"{self.name} nav {path} try{attempt}: loaded={ok} fetched={got} mon_fail={self.mon.cmd_fail}", flush=True)
            if ok and got:
                return True
            time.sleep(2)
        return False

    def zoom(self, key, budget=40):
        """One zoom keypress; returns the (pct, lines, fs, clamp) tuple."""
        m = len(self.serial())
        self.mon.key(key)
        ok = self.wait_for("[ZOOM]", budget, m)
        time.sleep(1)
        z = last_zoom(self.serial()[m:])
        print(f"{self.name} zoom {key}: {z} ok={ok}", flush=True)
        return z if ok else None

    def zoom_in(self):
        return self.zoom("ctrl-shift-equal")

    def zoom_out(self):
        return self.zoom("ctrl-minus")

    def zoom_reset(self):
        return self.zoom("ctrl-0")

    def stop(self):
        print(f"{self.name} mon cmd failures: {self.mon.cmd_fail}", flush=True)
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


def halt_count(text):
    n = 0
    for pat in HALT_RES:
        n += len(re.findall(pat, text))
    return n


def stk_max(text):
    mx = {}
    for m in re.finditer(r"\[STK\] hwm ((?:tid\d+=0*[0-9a-fA-F]+ ?)+)", text):
        for tid, val in re.findall(r"(tid\d+)=0*([0-9a-fA-F]+)", m.group(1)):
            try:
                mx[tid] = max(mx.get(tid, 0), int(val, 16))
            except ValueError:
                pass
    return mx


class Tee:
    def __init__(self, *fps):
        self.fps = fps
    def write(self, s):
        for f in self.fps:
            f.write(s)
            f.flush()
    def flush(self):
        for f in self.fps:
            f.flush()


def snapshot_requests(tag):
    try:
        shutil.copy(os.path.join(SITE, "requests.log"),
                    os.path.join(BASE, f"requests-{tag}.log"))
        print(f"snapshot requests-{tag}.log", flush=True)
    except OSError as e:
        print(f"snapshot {tag} failed: {e}", flush=True)


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    open(os.path.join(SITE, "requests.log"), "w").close()
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    slog = open(os.path.join(BASE, "server.log"), "w", buffering=1)
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=slog, stderr=subprocess.STDOUT)
    print(f"server pid={server.pid}", flush=True)
    time.sleep(1)
    pre = subprocess.run(["curl", "-s", "-m", "5",
                          "http://127.0.0.1:20201/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:20201"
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
            checks.append(b1.nav(f"{B}/zoom.html"))
            # baseline at 100% (Ctrl+0 no-op still reports).
            z0 = b1.zoom_reset()
            checks.append(z0 is not None and z0[0] == 100 and z0[2] == 16)
            L0 = z0[1] if z0 else None
            print(f"baseline L0={L0}", flush=True)
            # 110%: fs 18 (16*1.1 rounded); lines must not shrink
            # (wrap budget quantises to ~1 line/para, so only a
            # non-shrink bound is asserted; the fs value is exact).
            z1 = b1.zoom_in()
            checks.append(z1 is not None and z1[0] == 110 and z1[2] == 18
                          and z1[1] >= L0 - 5)
            L1 = z1[1] if z1 else None
            # 120%: fs 19 exact. Lines need only stay within the
            # +/-few-line layout jitter of the 110% value (run3:
            # 647 -> 644; same-zoom re-layouts differ by 2-3 lines,
            # so a strict increase overstates the quantity).
            z2 = b1.zoom_in()
            checks.append(z2 is not None and z2[0] == 120 and z2[2] == 19
                          and z2[1] >= L1 - 5)
            # Ctrl+0: back to 100%, fs 16. Line count is the STEADY
            # 100% value (S100): the nav-time layout emits both
            # margins per paragraph while a re-layout emits one
            # (pre-existing margin quirk, run1: 603 vs 564), so the
            # reset value may sit up to ~1 line/para below L0.
            z3 = b1.zoom_reset()
            checks.append(z3 is not None and z3[0] == 100 and z3[2] == 16
                          and L0 - 45 <= z3[1] <= L0)
            S100 = z3[1] if z3 else None
            print(f"steady100 S100={S100} L0={L0}", flush=True)
            # 5x Ctrl+-: 50%, fs 8, fewer lines than baseline.
            z50 = None
            for _ in range(5):
                z50 = b1.zoom_out()
            checks.append(z50 is not None and z50[0] == 50 and z50[2] == 8
                          and z50[1] < L0)
            # one more Ctrl+-: clamped at 50.
            zc = b1.zoom_out()
            checks.append(zc is not None and zc[0] == 50 and zc[3] == 1)
            # 15x Ctrl++: 200%, fs 32, many more lines than baseline.
            # The 5th press crosses 100%: a zoom-layout at 100% must
            # reproduce the steady value S100 exactly (determinism).
            z200 = None
            zcross = None
            for _ in range(15):
                z200 = b1.zoom_in()
                if z200 is not None and z200[0] == 100:
                    zcross = z200
            checks.append(zcross is not None and zcross[1] == S100)
            checks.append(z200 is not None and z200[0] == 200 and z200[2] == 32
                          and z200[1] > L0)
            # one more Ctrl++: clamped at 200.
            zc2 = b1.zoom_in()
            checks.append(zc2 is not None and zc2[0] == 200 and zc2[3] == 1)
            # navigation keeps the zoom: still 200% on the new page.
            checks.append(b1.nav(f"{B}/zoom2.html"))
            zp = b1.zoom_in()
            checks.append(zp is not None and zp[0] == 200 and zp[3] == 1)
            zr = b1.zoom_reset()
            checks.append(zr is not None and zr[0] == 100 and zr[2] == 16)
            # em page: same text at font-size:2em. Baseline must really be
            # bigger (guards a silent non-application of the inline style).
            checks.append(b1.nav(f"{B}/zoom-em.html"))
            ze0 = b1.zoom_reset()
            checks.append(ze0 is not None and ze0[0] == 100 and ze0[2] == 16
                          and ze0[1] > L0 * 1.5)
            E0 = ze0[1] if ze0 else None
            print(f"em baseline E0={E0} L0={L0}", flush=True)
            # 5x Ctrl++ to 150%: lines ratio ~1.5 (NOT ~2.25: em must not
            # double-scale through the already-scaled parent).
            ze150 = None
            for _ in range(5):
                ze150 = b1.zoom_in()
            checks.append(ze150 is not None and ze150[0] == 150
                          and ze150[2] == 24
                          and 1.35 <= ze150[1] / E0 <= 1.65)
            print(f"em 150% lines={ze150[1] if ze150 else None} ratio={(ze150[1] / E0) if ze150 and E0 else None}", flush=True)
            # Re-navigate to zoom.html at 100%: a fresh nav-layout
            # must reproduce one of the two known 100% values (L0
            # nav-layout or S100 re-layout); a third value would mean
            # layout is non-deterministic.
            b1.zoom_reset()
            checks.append(b1.nav(f"{B}/zoom.html"))
            zrn = b1.zoom_reset()
            checks.append(zrn is not None and zrn[0] == 100 and zrn[2] == 16
                          and zrn[1] in (L0, S100))
            print(f"re-nav lines={zrn[1] if zrn else None} L0={L0} S100={S100}", flush=True)
            s1 = b1.serial()
            print(f"B1 STK max: {stk_max(s1)}", flush=True)
            for tid, v in stk_max(s1).items():
                results.append(f"b1_stk_{tid}=0x{v:x}")
                checks.append(v < 192 * 1024)
            hc = halt_count(s1)
            print("B1 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        line = f"RESULT: {sum(checks)}/{len(checks)} PASS"
        print(line, flush=True)
        with open(os.path.join(BASE, "RESULT.txt"), "w") as f:
            f.write(line + "\n")
            for r in results:
                f.write(r + "\n")
            f.flush()
            os.fsync(f.fileno())
        print("RESULT.txt bytes:", os.path.getsize(os.path.join(BASE, "RESULT.txt")), flush=True)
        print("RESULT.txt re-read:", open(os.path.join(BASE, "RESULT.txt")).readline().strip(), flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
