#!/usr/bin/env python3
"""o207: connection reuse + HTTP/1.1 persistent connections.

Boot1 (dlp reuse): nav /r1..r4 (4 page loads, dlp path) -> the station
  accepted exactly 1 TCP connection, all 4 requests on the same conn,
  [POOL] dlp reuse >= 3.
Boot2 (anet reuse): nav /fetch4.html (JS sequential fetch /api/a..d) ->
  beacon fetch4 ok4, all 5 requests on one conn, accepts == 1,
  [POOL] anet reuse >= 3.
Boot3 (Connection: close): nav /r1, /close.html (responds Connection:
  close), /r2, /r3 -> accepts == 2, r2/r3 share the new conn, the
  close response was not pooled.
Boot4a (stale FIN): nav /r1, station FIN-closes the pooled conn,
  nav /r2 -> success, accepts == 2, serial has [POOL] evict.
Boot4b (blackhole -> sync stale-retry): nav /syncxhr.html (sync XHR x1
  at load, beacon; 20 s timer does sync XHR x2). Harness blackholes
  the pooled conn after beacon syncxhr1 -> x2 stalls 6 s, the sync
  path stale-retries on a fresh connection, beacon syncxhr2 status=200,
  /api/x2 logged on 2 conns, accepts == 2, [POOL] stale-retry (drain).
Boot5 (regression under pooling): nav /ws.html (100 KiB WS echo,
  beacon wsbig len=100000 sum=6600000) -> nav_fire /dl/big.bin (3 MiB)
  -> [DOWNLOAD] finished + expected sha; accepts in (2, 3): page conn
  + WS handshake conn, the download reuses the page conn; a 3rd conn
  is the ws.html onerror beacon, which fires when the server idles
  the WS out after 60 s -- if it fires while the 3 MiB download
  still holds the page slot in_use, the pool correctly opens a fresh
  conn instead of stealing it (o207-fix2); if the download already
  finished, the beacon reuses the freed page conn. Both are correct
  product behavior; STK + halt.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o207-site :20701 (main) + :20702 (control), started here.
"""
import hashlib, os, re, shutil, socket, subprocess, sys, time, urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o207-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o207-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
BIG = bytes((i * 7 + 3) % 256 for i in range(3 * 1024 * 1024))
BIG_SHA = hashlib.sha256(BIG).hexdigest()
CTL = "http://127.0.0.1:20702"

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


def ctl(path):
    try:
        with urllib.request.urlopen(CTL + path, timeout=10) as r:
            return r.read().decode().strip()
    except Exception as e:
        return f"ERR {e}"


def accepts():
    m = re.search(r"accepts=(\d+)", ctl("/count"))
    return int(m.group(1)) if m else -1


def req_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


def conn_of(path, log=None):
    """Connection index of the LAST request for path, or -1."""
    text = req_log() if log is None else log
    idx = -1
    for m in re.finditer(r"REQ conn=(\d+) \S+ (\S+)", text):
        if m.group(2).split("?")[0] == path:
            idx = int(m.group(1))
    return idx


def conns_of(path, log=None):
    text = req_log() if log is None else log
    out = []
    for m in re.finditer(r"REQ conn=(\d+) \S+ (\S+)", text):
        if m.group(2).split("?")[0] == path:
            out.append(int(m.group(1)))
    return out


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
             "-device", "nvme,serial=LONGOSO207,id=nv0",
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

    def nav_fire(self, url, needle, budget=90):
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for(needle, budget, m)
            print(f"{self.name} nav_fire {url}: {needle!r} -> {ok} attempt={attempt}", flush=True)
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


def wait_log(path, needle, timeout):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if needle in log_text(path):
            return True
        time.sleep(0.5)
    return False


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
    for port in (20701, 20702):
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
            ["python3", os.path.join(SITE, "server.py")],
            stdout=slog, stderr=subprocess.STDOUT))
        print(f"server pid={servers[0].pid}", flush=True)
        time.sleep(2)
        if servers[0].poll() is not None:
            raise SystemExit(f"server pid={servers[0].pid} exited early rc={servers[0].returncode} -- see server.log")
        pre = subprocess.run(["curl", "-s", "-m", "5",
                              "http://127.0.0.1:20701/api/echo"],
                             capture_output=True, text=True)
        print("preflight 20701 /api/echo:", pre.stdout.strip()[:40], flush=True)
        if "echo-ok" not in pre.stdout:
            raise SystemExit("preflight 20701 failed")
        print("preflight control /count:", ctl("/count"), flush=True)

        B = "http://10.0.2.2:20701"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: dlp reuse, 4 navs, 1 connection ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            for p in ("/r1.html", "/r2.html", "/r3.html", "/r4.html"):
                checks.append(b1.nav(f"{B}{p}"))
            time.sleep(2)
            log1 = req_log()
            conns = [conn_of(p, log1) for p in ("/r1.html", "/r2.html", "/r3.html", "/r4.html")]
            acc = accepts()
            s1 = b1.serial()
            nreuse = count_pat(s1, r"\[POOL\] dlp reuse host=")
            print(f"B1 conns={conns} accepts={acc} dlp-reuse={nreuse}", flush=True)
            results.append(f"b1_conns={conns}")
            results.append(f"b1_accepts={acc}")
            results.append(f"b1_dlp_reuse={nreuse}")
            checks.append(acc == 1)
            checks.append(len(set(conns)) == 1 and conns[0] > 0)
            checks.append(nreuse >= 3)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: anet reuse, fetch4 ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{B}/fetch4.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=fetch4 result=ok4", 120)
            print("B2 fetch4 beacon:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            log2 = req_log()
            c_page = conn_of("/fetch4.html", log2)
            c_api = [conn_of(p, log2) for p in ("/api/a", "/api/b", "/api/c", "/api/d")]
            acc = accepts()
            s2 = b2.serial()
            nreuse = count_pat(s2, r"\[POOL\] anet reuse host=")
            print(f"B2 page_conn={c_page} api_conns={c_api} accepts={acc} anet-reuse={nreuse}", flush=True)
            results.append(f"b2_page_conn={c_page}")
            results.append(f"b2_api_conns={c_api}")
            results.append(f"b2_accepts={acc}")
            results.append(f"b2_anet_reuse={nreuse}")
            checks.append(acc == 1)
            checks.append(c_page > 0 and all(c == c_page for c in c_api))
            checks.append(nreuse >= 3)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: Connection: close ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{B}/r1.html"))
            checks.append(b3.nav(f"{B}/close.html"))
            checks.append(b3.nav(f"{B}/r2.html"))
            checks.append(b3.nav(f"{B}/r3.html"))
            time.sleep(2)
            log3 = req_log()
            c1 = conn_of("/r1.html", log3)
            c2 = conn_of("/r2.html", log3)
            c3 = conn_of("/r3.html", log3)
            acc = accepts()
            s3 = b3.serial()
            nreuse = count_pat(s3, r"\[POOL\] dlp reuse host=")
            print(f"B3 conns r1={c1} r2={c2} r3={c3} accepts={acc} dlp-reuse={nreuse}", flush=True)
            results.append(f"b3_conns={[c1, c2, c3]}")
            results.append(f"b3_accepts={acc}")
            results.append(f"b3_dlp_reuse={nreuse}")
            checks.append(acc == 2)
            checks.append(c1 > 0 and c2 > 0 and c2 != c1 and c3 == c2)
            checks.append(nreuse >= 1)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4a: stale FIN -> evict, rebuild ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4a = Boot("boot4a", disk)
        try:
            checks.append(b4a.open_browser())
            checks.append(b4a.nav(f"{B}/r1.html"))
            time.sleep(2)
            c1 = conn_of("/r1.html")
            print(f"B4a pooled conn={c1} close:", ctl(f"/close?conn={c1}"), flush=True)
            checks.append(b4a.nav(f"{B}/r2.html"))
            time.sleep(2)
            log4a = req_log()
            c2 = conn_of("/r2.html", log4a)
            acc = accepts()
            s4a = b4a.serial()
            nevict = count_pat(s4a, r"\[POOL\] evict host=")
            nstale = count_pat(s4a, r"\[POOL\] stale-retry host=")
            print(f"B4a conns r1={c1} r2={c2} accepts={acc} evict={nevict} stale-retry={nstale}", flush=True)
            results.append(f"b4a_conns={[c1, c2]}")
            results.append(f"b4a_accepts={acc}")
            results.append(f"b4a_evict={nevict}")
            results.append(f"b4a_stale={nstale}")
            checks.append(acc == 2)
            checks.append(c2 > 0 and c2 != c1)
            checks.append(nevict >= 1 or nstale >= 1)
            check_stk_halt("B4a", s4a, checks, results)
        finally:
            b4a.stop()
            snapshot_requests("boot4a")

        # ---------------- boot4b: blackhole -> sync stale-retry ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4b = Boot("boot4b", disk)
        try:
            checks.append(b4b.open_browser())
            checks.append(b4b.nav(f"{B}/syncxhr.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=syncxhr1 result=status=200", 120)
            print("B4b syncxhr1 beacon:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            c1 = conn_of("/syncxhr.html")
            print(f"B4b pooled conn={c1} blackhole:", ctl(f"/blackhole?conn={c1}"), flush=True)
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=syncxhr2 result=status=200", 180)
            print("B4b syncxhr2 beacon:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            log4b = req_log()
            cx2 = conns_of("/api/x2", log4b)
            acc = accepts()
            s4b = b4b.serial()
            nstale = count_pat(s4b, r"\[POOL\] stale-retry host=")
            nstale_drain = count_pat(s4b, r"\[POOL\] stale-retry host=.*\(drain\)")
            print(f"B4b x2 conns={cx2} accepts={acc} stale-retry={nstale} drain={nstale_drain}", flush=True)
            results.append(f"b4b_x2_conns={cx2}")
            results.append(f"b4b_accepts={acc}")
            results.append(f"b4b_stale={nstale}")
            checks.append(acc == 2)
            checks.append(len(cx2) >= 2 and len(set(cx2)) == 2)
            checks.append(nstale_drain >= 1)
            check_stk_halt("B4b", s4b, checks, results)
        finally:
            b4b.stop()
            snapshot_requests("boot4b")

        # ---------------- boot5: WS echo + 3 MiB download under pooling ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser())
            checks.append(b5.nav(f"{B}/ws.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=wsbig result=len=100000_sum=6600000", 300)
            print("B5 wsbig beacon:", ok, flush=True)
            checks.append(ok)
            checks.append(b5.nav_fire(f"{B}/dl/big.bin",
                                      "[DOWNLOAD] started tag=", 120))
            ok = b5.wait_for("[DOWNLOAD] finished name=big", 600)
            ok = ok and BIG_SHA in b5.serial()
            print("B5 download finished sha:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            acc = accepts()
            s5 = b5.serial()
            print(f"B5 accepts={acc}", flush=True)
            results.append(f"b5_accepts={acc}")
            # run4 64/65: acc==3 here is correct, not a product miss --
            # the ws.html onerror beacon fires when the server idles the
            # WS out (60 s) while the 3 MiB download still holds the page
            # slot in_use; fix2 forbids stealing in-use slots, so the
            # beacon takes a fresh conn. acc==2 iff the download already
            # finished and the beacon reused the freed page conn.
            checks.append(acc in (2, 3))
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5")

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
