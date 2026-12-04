#!/usr/bin/env python3
"""o210: ALPN + HTTP/2 frame layer + HPACK acceptance.

Boot1 (h2c basic): nav h2c://10.0.2.2:21001/h2c.html -> loaded, beacon
  h2c ok; serial has [H2M] settings ok + h2m ok status=000000C8; server log has
  preface ok + decoded request headers with :method GET.
Boot2 (HPACK static + dynamic): nav /hpack.html -> beacon ok; serial has
  [HPACK] :status=200 and [HPACK] x-h2-dyn=dyn-value-1 exactly twice
  (response header via incremental indexing + trailer via dynamic
  index 62); server log has "hpack resp + trailers sent".
Boot3 (Huffman): nav /huff.html -> beacon ok; serial has
  [HPACK] x-huff=the quick brown fox ... (long Huffman value decoded).
Boot4 (GOAWAY downgrade): nav h2c://.../goaway.html -> serial has
  [H2M] goaway, the same URL loads over http:// (downgrade), beacon
  goaway ok; server log has HTTP/1.1 GET /goaway.html (tls=False).
Boot5 (h2 over TLS): nav https://10.0.2.2:21003/h2.html (TLS 1.3,
  ALPN h2) -> loaded, beacon h2 ok; nav https://10.0.2.2:21005/h2-12.html
  (TLS 1.2-only, ALPN h2) -> loaded, beacon h2-12 ok; nav
  https://10.0.2.2:21004/tls11.html (ALPN http/1.1 only) -> loaded via
  the HTTP/1.0-over-TLS path, beacon tls11 ok. Serial has alpn=h2 x2
  and alpn=http/1.1 x1.
Boot6 (big page + flow control): nav h2c://.../big.html -> beacon bigh2
  ok_len>100000; serial max [H2M] stream bytes > 100000.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o210-site :21001 (h2c+http) + :21002 (control) + :21003 (TLS h2)
  + :21005 (TLS 1.2 h2) + :21004 (TLS http/1.1), started here with the
  o210 venv python (hpack is venv-only).
"""
import os, re, shutil, socket, subprocess, sys, time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o210-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o210-site")
VENV_PY = os.path.expanduser("~/workspace/.scratch-o61/o210-venv/bin/python")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21002"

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


def beacon_ok(test, log=None):
    text = req_log() if log is None else log
    return f"BEACON test={test} result=ok" in text


def beacon_result(test, log=None):
    text = req_log() if log is None else log
    m = re.search(r"BEACON test=" + re.escape(test) + r" result=(\S+)", text)
    return m.group(1) if m else None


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
             "-device", "nvme,serial=LONGOSO210,id=nv0",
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
    for port in (21001, 21002, 21003, 21004, 21005):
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
                              "http://127.0.0.1:21001/h2c.html"],
                             capture_output=True, text=True)
        print("preflight 21001 /h2c.html:", pre.stdout.strip()[:40], flush=True)
        if "H2C-OK" not in pre.stdout:
            raise SystemExit("preflight 21001 failed")
        print("preflight control /count:", ctl("/count"), flush=True)

        H = "h2c://10.0.2.2:21001"
        S = "https://10.0.2.2"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: h2c basic ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{H}/h2c.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=h2c result=ok", 120)
            print("B1 beacon h2c:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            log1 = req_log()
            s1 = b1.serial()
            nsettings = count_pat(s1, r"\[H2M\] settings ok")
            nstatus = count_pat(s1, r"h2m ok status=000000C8")
            preface = "preface ok tls=False" in log1
            reqline = "H2C conn=" in log1 and "req [" in log1 and "':method', 'GET'" in log1
            print(f"B1 settings={nsettings} status200={nstatus} preface={preface} reqline={reqline}", flush=True)
            results.append(f"b1_settings={nsettings}")
            results.append(f"b1_status200={nstatus}")
            results.append(f"b1_preface={preface}")
            results.append(f"b1_reqline={reqline}")
            checks.append(nsettings >= 1)
            checks.append(nstatus >= 1)
            checks.append(preface)
            checks.append(reqline)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: HPACK static + dynamic ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{H}/hpack.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=hpack result=ok", 120)
            print("B2 beacon hpack:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            log2 = req_log()
            s2 = b2.serial()
            nstatus = count_pat(s2, r"\[HPACK\] :status=200")
            ndyn = count_pat(s2, r"\[HPACK\] x-h2-dyn=dyn-value-1")
            trailers = "hpack resp + trailers sent" in log2
            print(f"B2 hpack-status={nstatus} dyn-x2={ndyn} trailers-log={trailers}", flush=True)
            results.append(f"b2_hpack_status={nstatus}")
            results.append(f"b2_dyn={ndyn}")
            results.append(f"b2_trailers_log={trailers}")
            checks.append(nstatus >= 1)
            # response header (incremental indexing) + trailer (dynamic
            # index 62): exactly two decoded x-h2-dyn lines.
            checks.append(ndyn == 2)
            checks.append(trailers)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: Huffman ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{H}/huff.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=huff result=ok", 120)
            print("B3 beacon huff:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s3 = b3.serial()
            nhuff = count_pat(s3, r"\[HPACK\] x-huff=the quick brown fox jumps over the lazy dog")
            print(f"B3 huff-lines={nhuff}", flush=True)
            results.append(f"b3_huff={nhuff}")
            checks.append(nhuff >= 1)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: GOAWAY downgrade ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser())
            # h2c GOAWAY -> fetch_once downgrades to http:// once; the
            # nav still loads (via the downgraded HTTP/1.1 fetch).
            checks.append(b4.nav(f"{H}/goaway.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=goaway result=ok", 120)
            print("B4 beacon goaway:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            log4 = req_log()
            s4 = b4.serial()
            ngoaway = count_pat(s4, r"\[H2M\] goaway")
            http_retry = "REQ conn=" in log4 and "GET /goaway.html tls=False" in log4
            print(f"B4 goaway-lines={ngoaway} http-retry={http_retry}", flush=True)
            results.append(f"b4_goaway={ngoaway}")
            results.append(f"b4_http_retry={http_retry}")
            checks.append(ngoaway >= 1)
            checks.append(http_retry)
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")

        # ---------------- boot5: h2 over TLS (1.3 + 1.2) + TLS http/1.1 ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser())
            checks.append(b5.nav(f"{S}:21003/h2.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=h2 result=ok", 120)
            print("B5 beacon h2 (tls13):", ok, flush=True)
            checks.append(ok)
            checks.append(b5.nav(f"{S}:21005/h2-12.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=h2-12 result=ok", 120)
            print("B5 beacon h2-12 (tls12):", ok, flush=True)
            checks.append(ok)
            checks.append(b5.nav(f"{S}:21004/tls11.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=tls11 result=ok", 120)
            print("B5 beacon tls11:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s5 = b5.serial()
            nalpn_h2 = count_pat(s5, r"alpn=h2")
            nalpn_11 = count_pat(s5, r"alpn=http/1\.1")
            nstatus = count_pat(s5, r"h2m ok status=000000C8")
            print(f"B5 alpn-h2={nalpn_h2} alpn-http11={nalpn_11} h2-status200={nstatus}", flush=True)
            results.append(f"b5_alpn_h2={nalpn_h2}")
            results.append(f"b5_alpn_http11={nalpn_11}")
            results.append(f"b5_h2_status200={nstatus}")
            checks.append(nalpn_h2 >= 2)
            checks.append(nalpn_11 >= 1)
            checks.append(nstatus >= 2)
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5")

        # ---------------- boot6: big page + flow control ----------------
        print("reset:", ctl("/reset"), flush=True)
        b6 = Boot("boot6", disk)
        try:
            checks.append(b6.open_browser())
            checks.append(b6.nav(f"{H}/big.html"))
            # o210-note (same as o209 biggz): the beacon length is NOT
            # the page size -- els[].text is capped at 224 B, so
            # innerHTML tops out ~220 even for a 144 KiB page and the
            # markers cannot both appear in it (BAD_len=220). The
            # beacon firing proves the page rendered + its JS ran; the
            # size proof is the [H2M] stream bytes matching the bytes the
            # server sent (parsed from the server log below).
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=bigh2 result=", 120)
            print("B6 beacon bigh2 fired:", ok, flush=True)
            checks.append(ok)
            r = beacon_result("bigh2")
            print("B6 bigh2 beacon result:", r, flush=True)
            results.append(f"b6_bigh2={r}")
            checks.append(r is not None)
            time.sleep(2)
            log6 = req_log()
            mresp = re.search(r"resp /big\.html bytes=(\d+) status=200", log6)
            sent = int(mresp.group(1)) if mresp else 0
            print("B6 server sent bytes:", sent, flush=True)
            results.append(f"b6_server_sent={sent}")
            s6 = b6.serial()
            totals = [int(m.group(1)) for m in
                      re.finditer(r"\[H2M\] stream done id=\d+ cls=\d+ bytes=(\d+)", s6)]
            maxtot = max(totals) if totals else 0
            print("B6 max [H2M] stream bytes:", maxtot, flush=True)
            results.append(f"b6_max_data_total={maxtot}")
            checks.append(maxtot > 100000)
            checks.append(sent > 100000 and maxtot == sent)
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
