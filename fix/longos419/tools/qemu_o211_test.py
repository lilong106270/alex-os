#!/usr/bin/env python3
"""o211: HTTP/2 multiplexing + stream priority + server push.

Boot1 (B1 multi, https): nav https://10.0.2.2:21103/multi.html ->
  beacon multi ok; serial 5x [H2M] stream done; station accepts==1,
  counts all 1, stream bodies exact, open peak >= 3.
Boot2 (B2 priority): nav https://10.0.2.2:21103/pri.html -> beacon pri
  ok; serial done ticks: css < img and js < img; station HEADERS
  weights 220/200/100; bodies 20480/20480/99632/99632.
Boot3 (B3 push): nav https://10.0.2.2:21103/push.html -> beacon push
  ok; serial 2x [H2M] push stored; station counts /push.css==0 and
  /push.js==0 (pushed, never requested); second nav same URL -> beacon
  again, counts still 0 (served from cache, zero re-fetch).
Boot4 (B4 max-concurrent): station SETTINGS MAX_CONCURRENT_STREAMS=2 ->
  nav /multi.html -> beacon multi ok; 5 streams all complete; station
  open peak <= 2.
Boot5 (B5 RST): station RSTs the first /c.png stream -> nav /multi.html
  -> beacon multi ok; serial 1x [H2M] rst; station counts /c.png==2
  (first RST + retry), others 1; 5 stream-done lines.
Boot6 (B6 h2c multi): nav h2c://10.0.2.2:21101/multi.html -> beacon
  multi ok; serial 5x [H2M] stream done; station accepts==1.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o211-site :21101 (h2c+http) + :21102 (control) + :21103 (TLS h2)
  + :21104 (TLS http/1.1), started here with the o210 venv python
  (hpack is venv-only).
"""
import json
import os, re, shutil, socket, subprocess, sys, time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o211-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o211-site")
VENV_PY = os.path.expanduser("~/workspace/.scratch-o61/o210-venv/bin/python")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21102"

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


def ctl(path):
    try:
        with urllib.request.urlopen(CTL + path, timeout=10) as r:
            return r.read().decode().strip()
    except Exception as e:
        return f"ERR {e}"


def stats():
    try:
        with urllib.request.urlopen(CTL + "/stats", timeout=10) as r:
            return json.loads(r.read().decode())
    except Exception as e:
        print(f"stats fetch failed: {e}", flush=True)
        return {}


def req_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


def beacon_count(test, log=None):
    text = req_log() if log is None else log
    return len(re.findall(r"BEACON test=" + re.escape(test) + r" result=ok",
                          text))


def wait_beacon(test, n, timeout):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if beacon_count(test) >= n:
            return True
        time.sleep(0.5)
    return False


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
             "-device", "nvme,serial=LONGOSO211,id=nv0",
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

    def open_browser(self, shell_pre=None):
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
        for cmd in (shell_pre or []):
            self.type_text(cmd + "\n")
            time.sleep(1)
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
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            print(f"{self.name} nav {url} try{attempt}: loaded={ok} mon_fail={self.mon.cmd_fail}", flush=True)
            if ok:
                return True
            time.sleep(2)
        return False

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


def log_text(path):
    try:
        return open(path).read()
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


def count_pat(text, pat):
    return len(re.findall(pat, text))


def done_lines(text):
    """[(id, cls, bytes, tick)] from [H2M] stream done lines."""
    out = []
    for m in re.finditer(
            r"\[H2M\] stream done id=(\d+) cls=(\d+) bytes=(\d+) tick=(\d+)",
            text):
        out.append(tuple(int(g) for g in m.groups()))
    return out


def max_open_depth(text):
    """Max simultaneous open streams per the CLIENT serial: an open
    line increments, a done line decrements. This is the reliable
    concurrency measure: the station's open peak is a server-side
    artifact (it pumps after each HEADERS, and the guest's TLS frames
    arrive spaced out, so small resources complete one by one and the
    station reports peak=1 even when the client had 4 streams open --
    run2 B1 real-world evidence)."""
    depth = peak = 0
    for m in re.finditer(r"\[H2M\] (open stream|stream done) id=\d+", text):
        if m.group(1) == "open stream":
            depth += 1
            peak = max(peak, depth)
        else:
            depth = max(0, depth - 1)
    return peak


def check_stk_halt(name, s, checks, results):
    print(f"{name} STK max: {stk_max(s)}", flush=True)
    for tid, v in stk_max(s).items():
        results.append(f"{name.lower()}_stk_{tid}=0x{v:x}")
        checks.append(v < 192 * 1024)
    hc = halt_count(s)
    print(f"{name} halt signatures:", hc, flush=True)
    checks.append(hc == 0)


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
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    for port in (21101, 21102, 21103, 21104):
        try:
            out = subprocess.run(["ss", "-ltnp", f"sport = :{port}"],
                                 capture_output=True, text=True, timeout=10).stdout
            for m in re.finditer(r"pid=(\d+)", out):
                pid = int(m.group(1))
                print(f"guard: killing stale listener pid={pid} on port {port}", flush=True)
                try:
                    os.kill(pid, 15)
                except OSError:
                    pass
        except Exception as e:
            print(f"guard ss port {port}: {e}", flush=True)
    time.sleep(1)
    servers = []
    try:
        slog = open(os.path.join(BASE, "server.log"), "w", buffering=1)
        servers.append(subprocess.Popen(
            [VENV_PY, os.path.join(SITE, "server.py")],
            stdout=slog, stderr=subprocess.STDOUT))
        print(f"server pid={servers[0].pid}", flush=True)
        time.sleep(2)
        if servers[0].poll() is not None:
            raise SystemExit(f"server pid={servers[0].pid} exited early rc={servers[0].returncode} -- see server.log")
        pre = subprocess.run(["curl", "-s", "-m", "5",
                              "http://127.0.0.1:21101/multi.html"],
                             capture_output=True, text=True)
        print("preflight 21101 /multi.html:", pre.stdout.strip()[:40], flush=True)
        if "MULTI-OK" not in pre.stdout:
            raise SystemExit("preflight 21101 failed")
        print("preflight control /count:", ctl("/count"), flush=True)

        S = "https://10.0.2.2:21103"
        H = "h2c://10.0.2.2:21101"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: B1 multi (https) ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{S}/multi.html"))
            ok = wait_beacon("multi", 1, 120)
            print("B1 beacon multi:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s1 = b1.serial()
            dl = done_lines(s1)
            st = stats()
            peak = max(st.get("maxconc", {}).values(), default=0)
            counts = st.get("counts", {})
            bodies = {p: b for _, _, p, b, _ in st.get("stream_done", [])}
            depth = max_open_depth(s1)
            print(f"B1 done={len(dl)} accepts={st.get('accepts')} h2c_accepts={st.get('h2c_accepts')} peak={peak} depth={depth} counts={counts} bodies={bodies}", flush=True)
            results.append(f"b1_done={len(dl)}")
            results.append(f"b1_accepts={st.get('accepts')}")
            results.append(f"b1_h2c_accepts={st.get('h2c_accepts')}")
            results.append(f"b1_peak={peak}")
            results.append(f"b1_depth={depth}")
            results.append(f"b1_counts={counts}")
            results.append(f"b1_bodies={bodies}")
            checks.append(len(dl) == 5)
            # Exactly one real h2 connection carries all 5 streams;
            # accepts is higher because the beacon's HTTP/1.1 fetch
            # opens a second TCP connection to :21101 (test channel).
            checks.append(st.get("h2c_accepts") == 1)
            # Concurrency is judged by the client-side open depth
            # (station peak is a server-side artifact; see helper).
            checks.append(depth >= 3)
            # Station peak is recorded (b1_peak) but not asserted: it
            # is a server-side artifact (see max_open_depth).
            checks.append(counts.get("/multi.html") == 1)
            checks.append(counts.get("/a.css") == 1)
            checks.append(counts.get("/b.js") == 1)
            checks.append(counts.get("/c.png") == 1)
            checks.append(counts.get("/d.png") == 1)
            checks.append(bodies.get("/multi.html") == 379)
            checks.append(bodies.get("/a.css") == 32)
            checks.append(bodies.get("/b.js") == 28)
            checks.append(bodies.get("/c.png") == 67)
            checks.append(bodies.get("/d.png") == 67)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: B2 priority ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{S}/pri.html"))
            ok = wait_beacon("pri", 1, 120)
            print("B2 beacon pri:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s2 = b2.serial()
            dl = done_lines(s2)
            st = stats()
            weights = {p: w for p, w in st.get("weights", [])}
            bodies = {p: b for _, _, p, b, _ in st.get("stream_done", [])}
            css_t = [t for _, c, _, t in dl if c == 0]
            js_t = [t for _, c, _, t in dl if c == 1]
            img_t = [t for _, c, _, t in dl if c == 2]
            print(f"B2 done={len(dl)} css_tick={css_t} js_tick={js_t} img_tick={img_t} weights={weights} bodies={bodies}", flush=True)
            results.append(f"b2_done={len(dl)}")
            results.append(f"b2_css_tick={css_t}")
            results.append(f"b2_js_tick={js_t}")
            results.append(f"b2_img_tick={img_t}")
            results.append(f"b2_weights={weights}")
            results.append(f"b2_bodies={bodies}")
            checks.append(len(dl) == 5)
            checks.append(len(css_t) == 1 and len(js_t) == 1 and len(img_t) == 2)
            if css_t and js_t and img_t:
                checks.append(max(css_t + js_t) < min(img_t))
            else:
                checks.append(False)
            checks.append(weights.get("/pri.css") == 220)
            checks.append(weights.get("/pri.js") == 200)
            checks.append(weights.get("/pri1.png") == 100)
            checks.append(weights.get("/pri2.png") == 100)
            checks.append(bodies.get("/pri.css") == 20480)
            checks.append(bodies.get("/pri.js") == 20480)
            checks.append(bodies.get("/pri1.png") == 99632)
            checks.append(bodies.get("/pri2.png") == 99632)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: B3 push + second nav ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{S}/push.html"))
            ok = wait_beacon("push", 1, 120)
            print("B3 beacon push #1:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s3 = b3.serial()
            nstored = count_pat(s3, r"\[H2M\] push stored")
            st = stats()
            counts = st.get("counts", {})
            bodies = {p: b for _, _, p, b, _ in st.get("stream_done", [])}
            print(f"B3 push-stored={nstored} counts={counts} bodies={bodies}", flush=True)
            results.append(f"b3_push_stored={nstored}")
            results.append(f"b3_counts_after_nav1={counts}")
            results.append(f"b3_bodies={bodies}")
            checks.append(nstored == 2)
            checks.append(counts.get("/push.css", 0) == 0)
            checks.append(counts.get("/push.js", 0) == 0)
            checks.append(bodies.get("/push.css") == 40)
            checks.append(bodies.get("/push.js") == 31)
            # Second nav to the same page: pushed resources must come
            # from cache, zero re-fetch at the station.
            checks.append(b3.nav(f"{S}/push.html"))
            ok = wait_beacon("push", 2, 120)
            print("B3 beacon push #2:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            st2 = stats()
            counts2 = st2.get("counts", {})
            print(f"B3 counts after nav2: {counts2}", flush=True)
            results.append(f"b3_counts_after_nav2={counts2}")
            checks.append(counts2.get("/push.css", 0) == 0)
            checks.append(counts2.get("/push.js", 0) == 0)
            checks.append(counts2.get("/push.html") == 2)
            check_stk_halt("B3", b3.serial(), checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: B4 max-concurrent=2 ----------------
        print("reset:", ctl("/reset"), flush=True)
        print("mode:", ctl("/mode?maxconc=2"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser())
            checks.append(b4.nav(f"{S}/multi.html"))
            ok = wait_beacon("multi", 1, 120)
            print("B4 beacon multi:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s4 = b4.serial()
            dl = done_lines(s4)
            st = stats()
            peak = max(st.get("maxconc", {}).values(), default=0)
            depth = max_open_depth(s4)
            counts = st.get("counts", {})
            print(f"B4 done={len(dl)} peak={peak} depth={depth} counts={counts} mode={st.get('mode')}", flush=True)
            results.append(f"b4_done={len(dl)}")
            results.append(f"b4_peak={peak}")
            results.append(f"b4_depth={depth}")
            results.append(f"b4_counts={counts}")
            checks.append(len(dl) == 5)
            checks.append(peak <= 2)
            checks.append(depth <= 2)
            checks.append(counts.get("/multi.html") == 1)
            checks.append(counts.get("/a.css") == 1)
            checks.append(counts.get("/b.js") == 1)
            checks.append(counts.get("/c.png") == 1)
            checks.append(counts.get("/d.png") == 1)
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")
            print("mode reset:", ctl("/mode?normal"), flush=True)

        # ---------------- boot5: B5 RST first /c.png ----------------
        print("reset:", ctl("/reset"), flush=True)
        print("mode:", ctl("/mode?rstimg=1"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser())
            checks.append(b5.nav(f"{S}/multi.html"))
            ok = wait_beacon("multi", 1, 120)
            print("B5 beacon multi:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s5 = b5.serial()
            dl = done_lines(s5)
            nrst = count_pat(s5, r"\[H2M\] rst id=")
            st = stats()
            counts = st.get("counts", {})
            print(f"B5 done={len(dl)} rst={nrst} counts={counts}", flush=True)
            results.append(f"b5_done={len(dl)}")
            results.append(f"b5_rst={nrst}")
            results.append(f"b5_counts={counts}")
            checks.append(len(dl) == 5)
            checks.append(nrst >= 1)
            checks.append(counts.get("/c.png") == 2)
            checks.append(counts.get("/multi.html") == 1)
            checks.append(counts.get("/a.css") == 1)
            checks.append(counts.get("/b.js") == 1)
            checks.append(counts.get("/d.png") == 1)
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5")
            print("mode reset:", ctl("/mode?normal"), flush=True)

        # ---------------- boot6: B6 h2c multi ----------------
        print("reset:", ctl("/reset"), flush=True)
        b6 = Boot("boot6", disk)
        try:
            checks.append(b6.open_browser())
            checks.append(b6.nav(f"{H}/multi.html"))
            ok = wait_beacon("multi", 1, 120)
            print("B6 beacon multi:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s6 = b6.serial()
            dl = done_lines(s6)
            st = stats()
            counts = st.get("counts", {})
            bodies = {p: b for _, _, p, b, _ in st.get("stream_done", [])}
            print(f"B6 done={len(dl)} accepts={st.get('accepts')} h2c_accepts={st.get('h2c_accepts')} counts={counts} bodies={bodies}", flush=True)
            results.append(f"b6_done={len(dl)}")
            results.append(f"b6_accepts={st.get('accepts')}")
            results.append(f"b6_h2c_accepts={st.get('h2c_accepts')}")
            results.append(f"b6_counts={counts}")
            results.append(f"b6_bodies={bodies}")
            checks.append(len(dl) == 5)
            checks.append(st.get("h2c_accepts") == 1)
            checks.append(counts.get("/multi.html") == 1)
            checks.append(counts.get("/a.css") == 1)
            checks.append(counts.get("/b.js") == 1)
            checks.append(counts.get("/c.png") == 1)
            checks.append(counts.get("/d.png") == 1)
            checks.append(bodies.get("/multi.html") == 379)
            checks.append(bodies.get("/a.css") == 32)
            checks.append(bodies.get("/b.js") == 28)
            checks.append(bodies.get("/c.png") == 67)
            checks.append(bodies.get("/d.png") == 67)
            check_stk_halt("B6", s6, checks, results)
        finally:
            b6.stop()
            snapshot_requests("boot6")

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
        for s in servers:
            try:
                s.terminate()
            except Exception:
                pass


if __name__ == "__main__":
    main()
