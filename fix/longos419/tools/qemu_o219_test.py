#!/usr/bin/env python3
"""o219: tab literal-concurrency subset (LX path) -- live tab switch +
background TICK.

Two origins (ports differ): A=10.0.2.2:21901 counter page (setInterval
500 ms, fetch /ping?n=<n>); B=10.0.2.2:21902 bg page (same interval
/bping, plus a fetch('/slow') (8 s server delay) -> /slowdone beacon).

Flow (one boot, LX disk via LONGOS_WITH_SBXREND=1):
  s1 tab0 -> A; wait A ping n>=4 (n_land = max landed A n).
  s2 Ctrl+T tab1 -> B. B's page fires /slow when its counter hits 30
     (guest timers are heavily dilated under TCG; a count trigger is
     tempo-proof). A is backgrounded from the Ctrl+T on.
  C1 window = [SLOW-START-35 s, SLOW-START-5 s] (late window: the
     in-flight ping flush from A's foreground era has drained by then;
     base1 tail <= ~25 s after switch):
     fixed: >=1 A ping lands there (background timers run).
     baseline: none lands (TICK only goes to active; JS frozen).
  s3 on SLOW-START (+~2 s, slow in flight) click tab0; W2 75 s
     (B backgrounded with slow in flight):
     fixed: /slowdone arrives inside W2 (C2), no new GET
            /counter.html (C3), A pings in [s3+15, s3+75] contain no
            n<=3 and >=1 lands (C4), [TAB] live (C7a).
     baseline: no slowdone in W2, GET /counter.html #2, A restarts
            (n=1 lands in the C4 window).
  s4 click tab1; W3 60 s:
     fixed: no new GET /bg.html (C5a), B pings in [s4+15, s4+60] no
            n<=3 and >=1 lands (C5b), [TAB] live (C7b).
     baseline: GET /bg.html #2, B restarts (n=1 lands), slowdone
            finally settles on reactivation.
  s5 (fixed only) tab1 nav -> A-origin /plain.html (replaces the A
     session's page); click tab0 -> counter must RELOAD (C6 fallback).
Baseline mode: O219_BASELINE=1 records MEASURE lines, does not fail
C1-C7 (boot/nav sanity still counted). RESULT -> <state>/RESULT.txt.
"""
import os, re, shutil, socket, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASELINE = os.environ.get("O219_BASELINE") == "1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/tab-concurrency/o219-{RUN}-state")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
TAB_Y = 115
A = "http://10.0.2.2:21901"
B = "http://10.0.2.2:21902"

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
SLOG = os.path.join(BASE, "site.log")
_slog_lock = threading.Lock()
_t0 = time.monotonic()


def slog(tag, detail=""):
    with _slog_lock:
        with open(SLOG, "a") as fh:
            fh.write("@%.2f %s %s\n" % (time.monotonic() - _t0, tag, detail))


def site_lines():
    try:
        with open(SLOG) as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def pings(tag):
    """[(t, n)] for 'A-PING n' / 'B-PING n' lines."""
    out = []
    for ln in site_lines():
        m = re.match(r"@(\d+\.\d+) %s n=(\d+)" % tag, ln)
        if m:
            out.append((float(m.group(1)), int(m.group(2))))
    return out


def get_count(path):
    return sum(1 for ln in site_lines() if (" GET " + path) in ln)


def reports():
    """[(arrival, n, svr)] from 'REPORT n=<n> svr=<t>' lines."""
    out = []
    for ln in site_lines():
        m = re.match(r"@(\d+\.\d+) REPORT n=(\d+) svr=(\d+\.\d+)", ln)
        if m:
            out.append((float(m.group(1)), int(m.group(2)),
                        float(m.group(3))))
    return out


def slowdones():
    """[(arrival, svr)] from 'SLOWDONE svr=<t>' lines."""
    out = []
    for ln in site_lines():
        m = re.match(r"@(\d+\.\d+) SLOWDONE svr=(\d+\.\d+)", ln)
        if m:
            out.append((float(m.group(1)), float(m.group(2))))
    return out


def has_tag(tag):
    return any((" " + tag) in ln or ln.endswith(tag) for ln in site_lines())


COUNTER = (b"<html><head><title>counterA</title></head><body>counterA"
           b"<script>var n=0;function loop(){"
           b"fetch('/stamp').then(function(r){return r.text();}).then("
           b"function(t){n++;fetch('/report?n='+n+'&svr='+t);"
           b"setTimeout(loop,1000);},"
           b"function(){setTimeout(loop,3000);});}loop();"
           b"</script></body></html>")
BG = (b"<html><head><title>bgB</title></head><body>bgB"
      b"<script>var n=0;var sd=0;"
      b"function ping(){n++;fetch('/bping?n='+n);}"
      b"function resume(){setInterval(ping,1000);}"
      b"var bd=0;function done(t){if(bd)return;"
      b"fetch('/slowdone?svr='+t).then(function(){bd=1;},"
      b"function(){setTimeout(function(){done(t);},3000);});"
      b"setTimeout(function(){done(t);},15000);}"
      b"function trySlow(){if(sd)return;"
      b"fetch('/slow').then(function(r){return r.text();}).then("
      b"function(t){sd=1;done(t);resume();},"
      b"function(){setTimeout(trySlow,3000);});"
      b"setTimeout(trySlow,20000);}"
      b"var iv=setInterval(function(){n++;"
      b"if(n>=30){clearInterval(iv);trySlow();}"
      b"else{fetch('/bping?n='+n);}},1000);"
      b"</script></body></html>")
PLAIN = b"<html><head><title>plainA</title></head><body>plainA</body></html>"


def make_handler(kind):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _send(self, body, ctype="text/html"):
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            p = self.path
            if kind == "A":
                if p.startswith("/counter.html"):
                    slog("GET", "/counter.html"); self._send(COUNTER)
                elif p.startswith("/stamp"):
                    body = ("%.2f" % (time.monotonic() - _t0)).encode()
                    self._send(body, "text/plain")
                elif p.startswith("/report"):
                    mn = re.search(r"n=(\d+)", p)
                    ms = re.search(r"svr=(\d+\.\d+)", p)
                    slog("REPORT", "n=%s svr=%s" % (
                        mn.group(1) if mn else "?",
                        ms.group(1) if ms else "?"))
                    self._send(b"ok", "text/plain")
                elif p.startswith("/plain.html"):
                    slog("GET", "/plain.html"); self._send(PLAIN)
                else:
                    self._send(b"nf", "text/plain")
            else:
                if p.startswith("/bg.html"):
                    slog("GET", "/bg.html"); self._send(BG)
                elif p.startswith("/bping"):
                    m = re.search(r"n=(\d+)", p)
                    slog("B-PING", "n=" + (m.group(1) if m else "?"))
                    self._send(b"ok", "text/plain")
                elif p.startswith("/slowdone"):
                    ms = re.search(r"svr=(\d+\.\d+)", p)
                    slog("SLOWDONE", "svr=" + (ms.group(1) if ms else "?"))
                    self._send(b"ok", "text/plain")
                elif p.startswith("/slow"):
                    slog("SLOW-START")
                    time.sleep(15)
                    try:
                        body = ("%.2f" % (time.monotonic() - _t0)).encode()
                        self._send(body, "text/plain")
                        slog("SLOW-SENT")
                    except (BrokenPipeError, ConnectionResetError):
                        slog("SLOW-ABORT")
                else:
                    self._send(b"nf", "text/plain")
    return H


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


class Boot:
    def __init__(self, name, disk):
        self.name = name
        self.dir = os.path.join(BASE, name)
        os.makedirs(self.dir)
        self.log = f"{self.dir}/serial.log"
        self.sock1 = f"{self.dir}/mon1.sock"
        self.sock2 = f"{self.dir}/mon2.sock"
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
             "-device", "nvme,serial=LONGOSO219,id=nv0",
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
            self.mon.click(400, 500)
            time.sleep(1.5)
            self.type_text("gui browser\n")
            ok = self.wait_for("[BROWSE] open", 30)
        print(f"{self.name} browser open:", ok, flush=True)
        time.sleep(2)
        return ok

    def nav(self, url, budget=150):
        # PS/2 typing can garble (dropped/shift-latched keys -- known
        # harness hazard): verify the exact "[BROWSE] open <url>" line
        # before waiting for the load, and retry the whole entry.
        for attempt in (1, 2, 3):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.6)
            self.type_text(url + "\n", pace=0.42)
            ok_open = self.wait_for("[BROWSE] open " + url, 40, m)
            if not ok_open:
                print(f"{self.name} nav {url} try{attempt}: typed-garbled",
                      flush=True)
                time.sleep(2)
                continue
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(3)
            print(f"{self.name} nav {url} try{attempt}: loaded={ok}", flush=True)
            if ok:
                return True
            time.sleep(2)
        return False

    def ctrl_t(self, budget=60):
        m = len(self.serial())
        self.mon.key("ctrl-t")
        ok = self.wait_for("[TAB] new", budget, m)
        print(f"{self.name} ctrl-t new-tab:", ok, flush=True)
        time.sleep(2)
        return ok

    def click_tab(self, idx, ntab, budget=60):
        m = len(self.serial())
        seat_click(self.mon, tab_cell_x(idx, ntab), TAB_Y)
        ok = self.wait_for("[TAB] switch", budget, m)
        seg = self.serial()[m:]
        live = "[TAB] live" in seg
        print(f"{self.name} click tab{idx}: switch={ok} live={live}", flush=True)
        return ok, live


def wait_ping(tag, nmin, timeout=150):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        ps = pings(tag)
        if ps and max(n for _, n in ps) >= nmin:
            return True
        time.sleep(0.5)
    return False


def wait_reports(k, timeout=240):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if len(reports()) >= k:
            return True
        time.sleep(0.5)
    return False


def wait_tag(tag, timeout=60):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if has_tag(tag):
            return True
        time.sleep(0.5)
    return False


def main():
    results = []

    def check(name, ok, detail=""):
        results.append((name, bool(ok)))
        print(f"CHECK {name}: {'PASS' if ok else 'FAIL'} {detail}", flush=True)

    def measure(name, val):
        print(f"MEASURE {name}: {val}", flush=True)

    srv_a = ThreadingHTTPServer(("127.0.0.1", 21901), make_handler("A"))
    srv_b = ThreadingHTTPServer(("127.0.0.1", 21902), make_handler("B"))
    threading.Thread(target=srv_a.serve_forever, daemon=True).start()
    threading.Thread(target=srv_b.serve_forever, daemon=True).start()

    subprocess.check_call(
        ["python3", os.path.join(HERE, "make_uefi_disk.py"),
         "--efi", EFI, "--out", f"{BASE}/boot.raw"],
        stdout=subprocess.DEVNULL)
    env = dict(os.environ)
    env["LONGOS_WITH_SBXREND"] = "1"
    env["LONGOS_QEMU_LOG_DIR"] = BASE
    subprocess.check_call(
        ["python3", os.path.join(HERE, "make_ext2_root.py"),
         "--out", f"{BASE}/ext2-data.raw"],
        stdout=subprocess.DEVNULL, env=env)
    boot = Boot("boot1", f"{BASE}/ext2-data.raw")
    try:
        ok = boot.open_browser()
        check("boot+browser", ok)
        if not ok:
            return finish(boot, results)

        # s1: tab0 -> A counter (stamp->report round-trip loop)
        ok = boot.nav(A + "/counter.html")
        check("s1 nav A", ok)
        ok = wait_reports(2)
        check("s1 A reporting", ok)
        n_leave = max(n for _, n, _ in reports())
        measure("n_leave", n_leave)

        # s2: Ctrl+T tab1 -> B bg page; A is backgrounded from here
        t_bg = time.monotonic() - _t0
        ok = boot.ctrl_t()
        check("s2 ctrl-t", ok)
        ok = boot.nav(B + "/bg.html")
        check("s2 nav B", ok)
        ok = wait_ping("B-PING", 2)
        check("s2 B pinging", ok)
        ok = wait_tag("SLOW-START", 300)
        check("s2 slow started", ok)
        t_slow = None
        for ln in site_lines():
            m = re.match(r"@(\d+\.\d+) SLOW-START", ln)
            if m:
                t_slow = float(m.group(1))
        measure("t_slow", t_slow)

        # C1: a report whose stamp was generated in the late background
        # window AND which arrived before the s3 click proves the full
        # round trip (timer/fetch/continuation) ran while A was
        # backgrounded -- a pre-queued flush cannot forge the stamp.
        reps = reports()
        if t_slow is not None:
            a_c1 = [(arr, n, svr) for arr, n, svr in reps
                    if svr >= t_slow - 35 and arr <= t_slow + 2]
        else:
            a_c1 = []
        measure("A reports proving bg execution", a_c1)
        if BASELINE:
            measure("A bg frozen (no proof expected)", len(a_c1) == 0)
        else:
            check("C1 bg A round-trip executes", len(a_c1) >= 1,
                  f"proof={a_c1}")

        # s3: slow in flight; switch to tab0. W2 = 75 s, B backgrounded.
        time.sleep(2)
        t_s3 = time.monotonic() - _t0
        ok, live3 = boot.click_tab(0, 2)
        check("s3 switch to tab0", ok)
        t_w2 = time.monotonic() - _t0
        time.sleep(110)
        a_w2 = [(arr, n, svr) for arr, n, svr in reports() if arr >= t_w2 + 2]
        measure("A reports in C4 window", a_w2)
        measure("GET /counter.html after s3", get_count("/counter.html"))
        sd_w2 = [x for x in slowdones() if x[0] <= time.monotonic() - _t0]
        measure("slowdones by W2 end", sd_w2)
        if BASELINE:
            measure("A report tail after s3", reports()[-4:])
        else:
            check("C2 bg slow completes in W2",
                  any(svr >= (t_slow or 0) + 10 for _, svr in sd_w2),
                  f"sd_w2={sd_w2}")
            check("C7a live marker s3", live3)
            check("C3 no reload of A", get_count("/counter.html") == 1)
            check("C4 A seamless in W2",
                  len(a_w2) >= 1 and min(n for _, n, _ in a_w2) > 5,
                  f"a_w2={a_w2}")

        # s4: switch to tab1; W3 = 60 s
        ok, live4 = boot.click_tab(1, 2)
        check("s4 switch to tab1", ok)
        t_w3 = time.monotonic() - _t0
        time.sleep(75)
        b_w3 = [n for t, n in pings("B-PING") if t >= t_w3 + 2]
        measure("B pings in C5 window", b_w3)
        measure("GET /bg.html after s4", get_count("/bg.html"))
        if BASELINE:
            measure("B ping tail after s4", [n for _, n in pings("B-PING")][-6:])
            measure("slowdone after s4 (settle on reactivation)",
                    has_tag("SLOWDONE"))
        else:
            check("C7b live marker s4", live4)
            check("C5a no reload of B", get_count("/bg.html") == 1)
            check("C5b B seamless in W3",
                  len(b_w3) >= 1 and min(b_w3) > 5, f"b_w3={b_w3}")

        # s5 (fixed only): same-origin replacement -> fallback reload
        if not BASELINE:
            ok = boot.nav(A + "/plain.html")
            check("s5 nav plain (same origin as A)", ok)
            time.sleep(2)
            before = get_count("/counter.html")
            t_s5 = time.monotonic() - _t0
            ok, live5 = boot.click_tab(0, 2)
            check("s5 switch to tab0", ok)
            time.sleep(45)
            after = get_count("/counter.html")
            a_s5 = [n for arr, n, _ in reports() if arr >= t_s5 + 2]
            check("C6 fallback reload on origin-page replacement",
                  after == before + 1 and not live5 and
                  any(n <= 5 for n in a_s5),
                  f"before={before} after={after} live={live5} a_s5={a_s5}")
    finally:
        pass
    return finish(boot, results)


def finish(boot, results):
    try:
        text = boot.serial()
    except Exception:
        text = ""
    halts = 0
    for pat in HALT_RES:
        halts += len(re.findall(pat, text))
    results.append(("halt-scan-0", halts == 0))
    print(f"CHECK halt-scan-0: {'PASS' if halts == 0 else 'FAIL'} halts={halts}",
          flush=True)
    try:
        boot.p.terminate()
    except Exception:
        pass
    npass = sum(1 for _, ok in results if ok)
    line = f"RESULT {npass}/{len(results)} {'BASELINE' if BASELINE else ''}".strip()
    print(line, flush=True)
    with open(os.path.join(BASE, "RESULT.txt"), "w") as fh:
        for name, ok in results:
            fh.write(f"{name}: {'PASS' if ok else 'FAIL'}\n")
        fh.write(line + "\n")
    return 0 if npass == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
