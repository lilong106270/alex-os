#!/usr/bin/env python3
"""o199: multi-tab core (tab bar + Ctrl+T/W/Tab + per-tab history/scroll).
Boot1 (fresh disk): tab0 nav t1a->t1b; Ctrl+T tab1 nav t2a->t2b;
  Ctrl+T tab2 nav t3, PgDn x3 (scroll); switch tab0 (url t1b, scroll 0)
  -> back (t1a) -> forward (t1b); switch tab1 (url t2b, scroll 0)
  -> back (t2a) -> forward (t2b); switch tab2 (url t3, scroll > 0);
  close middle tab (x) -> n=2, cur=1 (old tab2); Ctrl+Tab -> tab1
  (url t3, scroll > 0); "+" button -> new tab about:start (n=3);
  Ctrl+T x5 -> n=8; 9th Ctrl+T -> [TAB] limit, n stays 8; halt scan.
RESULT is written to <state>/RESULT.txt as well as printed (o188
lesson: the tee'd harness log was never saved).
Geometry (window at (110,46), w=840): toolbar absolute y 74..98;
  tab bar absolute y 104..126 (center 115); cellw = 774/ntab;
  tab i center x = 110+8+i*cellw+cellw//2; tab i "x" center x =
  110+8+(i+1)*cellw-8; "+" center x = 110+8+ntab*cellw+13.
  Back button (127,84); forward button (161,85); address bar (300,85).
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o199-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o199-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]

TAB_Y = 115
BACK_BTN = (127, 84)
FWD_BTN = (161, 85)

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


def tab_cell_x(idx, ntab):
    cellw = 774 // ntab
    return 110 + 8 + idx * cellw + cellw // 2


def tab_close_x(idx, ntab):
    cellw = 774 // ntab
    return 110 + 8 + (idx + 1) * cellw - 8


def tab_plus_x(ntab):
    cellw = 774 // ntab
    return 110 + 8 + ntab * cellw + 13


TAB_SWITCH = re.compile(r"\[TAB\] switch cur=([0-9a-fA-F]+) scroll=([0-9a-fA-F]+) url=(.+)")
TAB_NEW = re.compile(r"\[TAB\] new n=([0-9a-fA-F]+) cur=([0-9a-fA-F]+)")
TAB_CLOSE = re.compile(r"\[TAB\] close idx=([0-9a-fA-F]+) n=([0-9a-fA-F]+) cur=([0-9a-fA-F]+)")


def last_switch(text):
    m = list(TAB_SWITCH.finditer(text))
    if not m:
        return None
    g = m[-1]
    return (int(g.group(1), 16), int(g.group(2), 16), g.group(3).strip())


def last_new(text):
    m = list(TAB_NEW.finditer(text))
    if not m:
        return None
    g = m[-1]
    return (int(g.group(1), 16), int(g.group(2), 16))


def last_close(text):
    m = list(TAB_CLOSE.finditer(text))
    if not m:
        return None
    g = m[-1]
    return (int(g.group(1), 16), int(g.group(2), 16), int(g.group(3), 16))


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
             "-device", "nvme,serial=LONGOSO199,id=nv0",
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
        path = url.split("19901", 1)[1]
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

    def ctrl(self, key, budget=120):
        """Send Ctrl+<key> (key in {"t","w","tab"}) and wait until a
        [TAB] line appears (a switch reloads the page over the
        network, so the line can take ~40s). Returns the serial
        segment since the keypress; caller parses the line."""
        m = len(self.serial())
        self.mon.key(f"ctrl-{key}")
        t0 = time.monotonic()
        while time.monotonic() - t0 < budget:
            if "[TAB] " in self.serial()[m:]:
                break
            time.sleep(0.4)
        time.sleep(3)
        return self.serial()[m:]

    def click_tab(self, idx, ntab, expect_url, expect_scroll=None, budget=90):
        """Click tab cell idx; True iff [TAB] switch shows expect_url
        (and expect_scroll when given)."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, tab_cell_x(idx, ntab), TAB_Y)
            ok = self.wait_for("[TAB] switch", budget, m)
            time.sleep(3)
            sw = last_switch(self.serial()[m:])
            print(f"{self.name} click_tab {idx}/{ntab} try{attempt}: switch={sw} want_url={expect_url} want_scroll={expect_scroll}", flush=True)
            if ok and sw and sw[2] == expect_url and (
                    expect_scroll is None or sw[1] == expect_scroll):
                return True
            time.sleep(2)
        return False

    def click_tab_close(self, idx, ntab, expect_n, expect_cur, budget=60):
        """Click the x zone of tab idx; True iff [TAB] close shows
        expect_n tabs and expect_cur active."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, tab_close_x(idx, ntab), TAB_Y)
            ok = self.wait_for("[TAB] close", budget, m)
            time.sleep(3)
            cl = last_close(self.serial()[m:])
            print(f"{self.name} click_close {idx}/{ntab} try{attempt}: close={cl} want n={expect_n} cur={expect_cur}", flush=True)
            if ok and cl and cl[1] == expect_n and cl[2] == expect_cur:
                return True
            time.sleep(2)
        return False

    def click_plus(self, ntab, expect_n, budget=60):
        """Click the + button; True iff [TAB] new n=<expect_n> and the
        new tab opened about:start."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, tab_plus_x(ntab), TAB_Y)
            ok = self.wait_for("[TAB] new", budget, m)
            time.sleep(3)
            nw = last_new(self.serial()[m:])
            opened = "[BROWSE] open about:start" in self.serial()[m:]
            print(f"{self.name} click_plus try{attempt}: new={nw} opened_start={opened} want_n={expect_n}", flush=True)
            if ok and nw and nw[0] == expect_n and opened:
                return True
            time.sleep(2)
        return False

    def click_toolbar(self, btn, expect_url, budget=60):
        """Click back/forward toolbar button; True iff [BROWSE] open
        <expect_url> follows."""
        m = len(self.serial())
        seat_click(self.mon, *btn)
        ok = self.wait_for(f"[BROWSE] open {expect_url}", budget, m)
        time.sleep(2)
        print(f"{self.name} toolbar {btn} -> {expect_url}: {ok}", flush=True)
        return ok

    def pgdn(self, times=1):
        for _ in range(times):
            self.mon.key("pgdn")
            time.sleep(2.5)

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
                          "http://127.0.0.1:19901/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:19901"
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
            # tab0: t1a -> t1b (history [t1a, t1b])
            checks.append(b1.nav(f"{B}/t1a.html"))
            checks.append(b1.nav(f"{B}/t1b.html"))
            # Ctrl+T -> tab1, nav t2a -> t2b
            seg = b1.ctrl("t")
            nw = last_new(seg)
            print("ctrl-t #1:", nw, flush=True)
            checks.append(nw is not None and nw[0] == 2 and nw[1] == 1)
            checks.append(b1.nav(f"{B}/t2a.html"))
            checks.append(b1.nav(f"{B}/t2b.html"))
            # Ctrl+T -> tab2, nav t3, scroll down 3x PgDn
            seg = b1.ctrl("t")
            nw = last_new(seg)
            print("ctrl-t #2:", nw, flush=True)
            checks.append(nw is not None and nw[0] == 3 and nw[1] == 2)
            checks.append(b1.nav(f"{B}/t3.html"))
            b1.pgdn(3)
            # switch to tab0: url t1b, scroll 0; back -> t1a; forward -> t1b
            checks.append(b1.click_tab(0, 3, f"{B}/t1b.html", 0))
            checks.append(b1.click_toolbar(BACK_BTN, f"{B}/t1a.html"))
            checks.append(b1.click_toolbar(FWD_BTN, f"{B}/t1b.html"))
            # switch to tab1: url t2b, scroll 0; back -> t2a; forward -> t2b
            checks.append(b1.click_tab(1, 3, f"{B}/t2b.html", 0))
            checks.append(b1.click_toolbar(BACK_BTN, f"{B}/t2a.html"))
            checks.append(b1.click_toolbar(FWD_BTN, f"{B}/t2b.html"))
            # switch to tab2: url t3, scroll > 0 (restored)
            sw = None
            m = len(b1.serial())
            seat_click(b1.mon, tab_cell_x(2, 3), TAB_Y)
            ok = b1.wait_for("[TAB] switch", 90, m)
            time.sleep(3)
            sw = last_switch(b1.serial()[m:])
            print(f"click_tab 2/3: switch={sw} want_url={B}/t3.html scroll>0", flush=True)
            checks.append(ok and sw is not None and sw[2] == f"{B}/t3.html" and sw[1] > 0)
            scrolled = sw[1] if sw else None
            # close middle tab (tab1, t2b) via x: n=2, cur=1 (old tab2)
            checks.append(b1.click_tab_close(1, 3, 2, 1))
            # Ctrl+Tab from tab1 (old tab2) cycles to tab0, then again to tab1
            seg = b1.ctrl("tab")
            sw = last_switch(seg)
            print("ctrl-tab #1:", sw, flush=True)
            checks.append(sw is not None and sw[0] == 0 and sw[2] == f"{B}/t1b.html")
            seg = b1.ctrl("tab")
            sw = last_switch(seg)
            print("ctrl-tab #2:", sw, flush=True)
            checks.append(sw is not None and sw[0] == 1 and sw[2] == f"{B}/t3.html"
                          and scrolled is not None and sw[1] == scrolled)
            # "+" button: new tab about:start (n=3)
            checks.append(b1.click_plus(2, 3))
            # fill to 8 tabs with Ctrl+T (n=4..8), then 9th is refused
            for want in (4, 5, 6, 7, 8):
                seg = b1.ctrl("t")
                nw = last_new(seg)
                print(f"ctrl-t fill -> {want}:", nw, flush=True)
                checks.append(nw is not None and nw[0] == want)
            seg = b1.ctrl("t")
            limited = "[TAB] limit" in seg
            no_new = "[TAB] new" not in seg
            print(f"9th ctrl-t: limit={limited} no_new={no_new}", flush=True)
            checks.append(limited and no_new)
            # close current tab (Ctrl+W, tab7) -> n=7
            seg = b1.ctrl("w")
            cl = last_close(seg)
            print("ctrl-w:", cl, flush=True)
            checks.append(cl is not None and cl[1] == 7)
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
