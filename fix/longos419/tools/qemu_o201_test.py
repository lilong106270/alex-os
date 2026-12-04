#!/usr/bin/env python3
"""o201: find in page (Ctrl+F bar, case-insensitive lines[] match).
Boot1 (fresh disk): nav /long.html (80 lines, "apple" on 4 lines,
  mixed case) -> Ctrl+F, type "apple", Enter -> jump 1/4 -> F3 x3 ->
  4/4 -> F3 wraps to 1/4 -> Shift+F3 back to 4/4 -> click ">" button
  -> wraps to 1/4 -> Esc (close, highlight restored, hcount unchanged)
  -> Ctrl+F, type "zzzznomatch", Enter -> notfound -> Esc -> halt scan.
RESULT is written to <state>/RESULT.txt as well as printed (o188
lesson: the tee'd harness log was never saved).
Geometry (window at (110,46), w=840, h=500): find bar is the status
  strip, absolute y 528..544; ">" button absolute x 580..606, y
  528..544, center (593,536). Address bar (300,85); back (127,84).
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o201-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o201-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]

NEXT_BTN = (593, 536)   # ">" button in the find bar (absolute coords)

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


FIND_JUMP = re.compile(r"\[FIND\] jump ([0-9a-fA-F]+)/([0-9a-fA-F]+) line=([0-9a-fA-F]+) hcount=([0-9a-fA-F]+)")
FIND_CLOSE = re.compile(r"\[FIND\] close hcount=([0-9a-fA-F]+) line=([0-9a-fA-F]+) bg=([0-9a-fA-F]+)")
FIND_OPEN = re.compile(r"\[FIND\] open hcount=([0-9a-fA-F]+)")
FIND_HL = 0xE8D800


def last_jump(text):
    m = list(FIND_JUMP.finditer(text))
    if not m:
        return None
    g = m[-1]
    return tuple(int(g.group(i), 16) for i in (1, 2, 3, 4))


def last_close(text):
    m = list(FIND_CLOSE.finditer(text))
    if not m:
        return None
    g = m[-1]
    return tuple(int(g.group(i), 16) for i in (1, 2, 3))


def last_open(text):
    m = list(FIND_OPEN.finditer(text))
    if not m:
        return None
    return int(m[-1].group(1), 16)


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
             "-device", "nvme,serial=LONGOSO201,id=nv0",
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
        path = url.split("20101", 1)[1]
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

    def ctrl_f(self, budget=30):
        """Ctrl+F; True iff [FIND] open follows."""
        m = len(self.serial())
        self.mon.key("ctrl-f")
        ok = self.wait_for("[FIND] open", budget, m)
        time.sleep(1)
        print(f"{self.name} ctrl-f: open={ok}", flush=True)
        return ok

    def type_find(self, query, budget=30):
        """Type the query into the find input and press Enter.
        Returns the [FIND] jump tuple or None."""
        m = len(self.serial())
        self.type_text(query + "\n")
        ok = self.wait_for("[FIND] jump", budget, m)
        time.sleep(1)
        j = last_jump(self.serial()[m:])
        print(f"{self.name} find {query!r}: jump={j} ok={ok}", flush=True)
        return j if ok else None

    def f3(self, shift=False, budget=30):
        """F3 (next) or Shift+F3 (previous). Returns the jump tuple."""
        m = len(self.serial())
        self.mon.key("shift-f3" if shift else "f3")
        ok = self.wait_for("[FIND] jump", budget, m)
        time.sleep(1)
        j = last_jump(self.serial()[m:])
        print(f"{self.name} {'shift-' if shift else ''}f3: jump={j} ok={ok}", flush=True)
        return j if ok else None

    def esc(self, budget=30):
        """Esc; returns the [FIND] close tuple or None."""
        m = len(self.serial())
        self.mon.key("esc")
        ok = self.wait_for("[FIND] close", budget, m)
        time.sleep(1)
        c = last_close(self.serial()[m:])
        print(f"{self.name} esc: close={c} ok={ok}", flush=True)
        return c if ok else None

    def click_next(self, budget=30):
        """Click the '>' button in the find bar. Returns the jump tuple."""
        m = len(self.serial())
        seat_click(self.mon, *NEXT_BTN)
        ok = self.wait_for("[FIND] jump", budget, m)
        time.sleep(1)
        j = last_jump(self.serial()[m:])
        print(f"{self.name} click-next: jump={j} ok={ok}", flush=True)
        return j if ok else None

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
                          "http://127.0.0.1:20101/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    # host-side expected match count: layout lines containing "apple"
    # (case-insensitive) in the served page; each <p> is one layout line.
    body = open(os.path.join(SITE, "long.html")).read()
    expected = sum(1 for ln in body.splitlines() if "apple" in ln.lower())
    print(f"host expected apple lines: {expected}", flush=True)
    B = "http://10.0.2.2:20101"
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
            checks.append(b1.nav(f"{B}/long.html"))
            checks.append(b1.ctrl_f())
            hc_open = last_open(b1.serial())
            print(f"hcount at open: {hc_open}", flush=True)
            checks.append(hc_open is not None)
            # 1/4: first match; total must equal the host grep count.
            j1 = b1.type_find("apple")
            checks.append(j1 is not None and j1[0] == 1 and j1[1] == expected
                          and j1[3] == hc_open)
            L1 = j1[2] if j1 else None
            # 2/4, 3/4, 4/4: strictly increasing layout lines.
            j2 = b1.f3()
            checks.append(j2 is not None and j2[0] == 2 and j2[1] == expected
                          and j2[2] > L1 and j2[3] == hc_open)
            L2 = j2[2] if j2 else None
            j3 = b1.f3()
            checks.append(j3 is not None and j3[0] == 3 and j3[1] == expected
                          and j3[2] > L2 and j3[3] == hc_open)
            L3 = j3[2] if j3 else None
            j4 = b1.f3()
            checks.append(j4 is not None and j4[0] == 4 and j4[1] == expected
                          and j4[2] > L3 and j4[3] == hc_open)
            L4 = j4[2] if j4 else None
            # wrap: next after the last returns to the first match.
            jw = b1.f3()
            checks.append(jw is not None and jw[0] == 1 and jw[1] == expected
                          and jw[2] == L1 and jw[3] == hc_open)
            # previous: Shift+F3 from the first match goes to the last.
            jp = b1.f3(shift=True)
            checks.append(jp is not None and jp[0] == 4 and jp[1] == expected
                          and jp[2] == L4 and jp[3] == hc_open)
            # ">" button: next from the last wraps to the first.
            jb = b1.click_next()
            checks.append(jb is not None and jb[0] == 1 and jb[1] == expected
                          and jb[2] == L1 and jb[3] == hc_open)
            # Esc: bar closes, highlight restored (bg != FIND_HL),
            # history count unchanged by all the find activity.
            c1 = b1.esc()
            checks.append(c1 is not None and c1[0] == hc_open
                          and c1[1] == L1 and c1[2] != FIND_HL)
            # no-result query: notfound + bar still closable.
            checks.append(b1.ctrl_f())
            m = len(b1.serial())
            b1.type_text("zzzznomatch\n")
            ok = b1.wait_for("[FIND] notfound zzzznomatch", 30, m)
            time.sleep(1)
            print(f"notfound zzzznomatch: {ok}", flush=True)
            checks.append(ok)
            c2 = b1.esc()
            checks.append(c2 is not None and c2[0] == hc_open)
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
