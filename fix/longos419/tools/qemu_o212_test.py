#!/usr/bin/env python3
"""o212: TLS session resumption (1.3 PSK + 1.2 session ID) + 0-RTT.

Boot1 (B1 1.3 wss resumption): nav https://10.0.2.2:21203/w1.html ->
  page opens wss://10.0.2.2:21203/echo twice (close + reopen), beacons
  test=w1 result=ws1=echo-ok,ws2=echo-ok. Station 21203 conns after the
  page load must show reused=1 at least twice (ws1 + ws2); serial
  resumed=psk at least twice.
Boot2 (B2 1.3 legacy resumption): shell tlsget 10.0.2.2 21205 /r13 twice
  -> 2nd serial resumed=psk, both bodies R13-OK; station 21205 reused
  sequence [0, 1].
Boot3 (B3 1.2 resumption): shell tlsget 10.0.2.2 21204 /r12 twice ->
  2nd serial resumed=sid, both bodies R12-OK; station 21204 reused [0, 1].
Boot4 (B4 0-RTT): s_server on :21207 (-early_data -max_early_data 16384,
  harness-fed responses). Shell: tlsget 21207 /early (full handshake,
  ticket) -> tls0rtt on -> tlsget 21207 /early -> s_server log shows
  "Early data received:" + GET; serial [TLS] 0rtt sent + accepted=1 and
  body EARLY-OK; then tls0rtt off. Exactly one [TLS] 0rtt sent line.
Boot5 (B5 refuse + fallback): shell: tls clear -> tlsget 21203
  /plain.html -> tlsget 21206 /r13 -> 2nd serial resumed=0, body R13-OK;
  station 21206 reused=0 (foreign 21203 ticket refused, full handshake
  still serves). The PSK offer itself has no serial diagnostic line;
  it is inferred from the stored ticket + same-host lookup -- the
  refusal and the fallback are what is directly proven here.
Boot6 (B6 h2 resumption): nav https://10.0.2.2:21203/h2.html -> beacon
  h2 -> sleep 130 s wall (h2conn idle TTL 6000 ticks = 60 s guest time,
  ~2x wall on TCG) -> nav same URL again -> beacon h2 #2; station 2nd
  21203 handshake reused=1, serial resumed=psk. No detour via 21205:
  the ticket table is keyed by host+suite (no port), so a 21205 nav
  would overwrite the 21203 ticket.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o212-site :21201 (h2c+http) + :21202 (control) + :21203 (TLS 1.3
  ALPN h2/http/1.1) + :21204 (TLS 1.2-only, OP_NO_TICKET) + :21205 (TLS
  1.3 http/1.1-only) + :21206 (refuse: independent context, same cert,
  different ticket keys) + :21207 (s_server 0-RTT, harness-managed).
  Started here with the o210 venv python (hpack is venv-only).
"""
import json
import os, re, shutil, socket, subprocess, sys, threading, time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o212-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o212-site")
VENV_PY = os.path.expanduser("~/workspace/.scratch-o61/o210-venv/bin/python")
TLS_DIR = os.path.expanduser("~/workspace/.scratch-o61/o166-tls")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21202"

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
    """Parse the plain-text /stats body:
    accepts=N, reused <port>=<count> per line."""
    out = {"accepts": 0, "reused": {}}
    try:
        with urllib.request.urlopen(CTL + "/stats", timeout=10) as r:
            body = r.read().decode()
    except Exception as e:
        print(f"stats fetch failed: {e}", flush=True)
        return out
    for line in body.splitlines():
        m = re.match(r"accepts=(\d+)", line)
        if m:
            out["accepts"] = int(m.group(1))
            continue
        m = re.match(r"reused (\d+)=(\d+)", line)
        if m:
            out["reused"][m.group(1)] = int(m.group(2))
    return out


def req_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


def wait_beacon_re(test, pattern, timeout):
    """Wait until requests.log has BEACON test=<test> result=<pattern>."""
    rx = re.compile(r"BEACON test=" + re.escape(test) + r" result=" + pattern)
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if rx.search(req_log()):
            return True
        time.sleep(0.5)
    return False


def tls_conns(port, log=None):
    """[(conn_idx, reused)] for TLS conns on port, in log order."""
    text = req_log() if log is None else log
    out = []
    for m in re.finditer(r"TLS conn=(\d+) port=%d .*? reused=(\d)" % port, text):
        out.append((int(m.group(1)), int(m.group(2))))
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
             "-device", "nvme,serial=LONGOSO212,id=nv0",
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

    def serial_settled(self, quiet_s=3.0, budget=20):
        """Read the serial only after its size is stable for quiet_s
        (run1 B2 under-read ticket-stored lines with a bare sleep)."""
        last = -1; stable_since = time.time()
        t0 = time.time()
        while time.time() - t0 < budget:
            try:
                sz = os.path.getsize(self.log)
            except OSError:
                sz = -1
            if sz == last:
                if time.time() - stable_since >= quiet_s:
                    break
            else:
                last = sz; stable_since = time.time()
            time.sleep(0.5)
        return self.serial()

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

    def to_shell(self):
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
        return True

    def run_shell(self, cmds):
        """cmds: [(cmd, marker_or_None, budget)]. Type each command in
        the desktop shell, waiting for its serial marker (or sleeping
        1.5 s when marker is None, e.g. screen-only confirmations)."""
        if not self.to_shell():
            return False
        ok = True
        for cmd, marker, budget in cmds:
            m = len(self.serial())
            self.type_text(cmd + "\n")
            if marker is None:
                time.sleep(1.5)
                print(f"{self.name} shell [{cmd}] (no marker, slept)", flush=True)
            else:
                got = self.wait_for(marker, budget, m)
                print(f"{self.name} shell [{cmd}] marker {marker!r}: {got}", flush=True)
                ok = ok and got
            time.sleep(1)
        return ok

    def open_browser(self, shell_pre=None):
        if not self.to_shell():
            return False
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


def resumed_kinds(text):
    return re.findall(r"\[TLS\] handshake ok .*? resumed=(psk|sid|0)", text)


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


class SServer0RTT:
    """s_server on :21207 (-early_data -max_early_data 16384). Feeds one
    HTTP response per echoed GET request. The 0-RTT connection's GET
    appears twice in the log (once in the 'Early data received:' dump,
    once as echoed socket data after the handshake); only the echoed
    copy (not preceded by 'Early data received:' within 200 bytes) gets
    a response -- answering the log copy would push the response before
    the handshake completes. Cap: 2 responses (B4 has 2 connections)."""
    RESP = (b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
            b"Content-Length: 8\r\nConnection: close\r\n\r\nEARLY-OK")

    def __init__(self):
        self.logpath = os.path.join(BASE, "sserver.log")
        self.logf = open(self.logpath, "w", buffering=1)
        self.proc = subprocess.Popen(
            ["stdbuf", "-o0", "openssl", "s_server", "-accept", "21207",
             "-cert", os.path.join(TLS_DIR, "chain_direct.pem"),
             "-key", os.path.join(TLS_DIR, "direct.key.pem"),
             "-tls1_3", "-early_data", "-max_early_data", "16384",
             "-naccept", "2"],
            stdin=subprocess.PIPE, stdout=self.logf,
            stderr=subprocess.STDOUT)
        self.sent = 0
        self.stop_flag = threading.Event()
        self.thread = threading.Thread(target=self._feed, daemon=True)
        self.thread.start()
        print(f"s_server pid={self.proc.pid}", flush=True)

    def _feed(self):
        seen = 0
        while not self.stop_flag.is_set():
            try:
                text = open(self.logpath, "rb").read().decode("utf-8", "replace")
            except OSError:
                text = ""
            # o212-fix6c: count every line-anchored "GET /early".
            # The old 200-char lookback skipped the real second GET:
            # s_server prints "Early data received:" immediately
            # before the early-data request, so the legitimate 0-RTT
            # GET was discarded as a "log dump copy" and no second
            # response was ever fed (leg 2 got 0 bytes).
            n = len(re.findall(r"(?m)^GET /early", text))
            while self.sent < min(n, 2):
                try:
                    self.proc.stdin.write(self.RESP)
                    self.proc.stdin.flush()
                except (BrokenPipeError, OSError) as e:
                    print(f"s_server feed write failed: {e}", flush=True)
                    return
                self.sent += 1
                print(f"s_server feed: response #{self.sent} sent", flush=True)
            if self.proc.poll() is not None:
                return
            time.sleep(0.2)

    def stop(self):
        self.stop_flag.set()
        try:
            self.proc.terminate()
        except Exception:
            pass
        time.sleep(0.5)
        try:
            self.proc.kill()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=5)
        except Exception:
            pass


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    for port in (21201, 21202, 21203, 21204, 21205, 21206, 21207):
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
    sserver = None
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
                              "http://127.0.0.1:21201/plain.html"],
                             capture_output=True, text=True)
        print("preflight 21201 /plain.html:", pre.stdout.strip()[:40], flush=True)
        if "PLAIN-OK" not in pre.stdout:
            raise SystemExit("preflight 21201 failed")
        print("preflight control /count:", ctl("/count"), flush=True)

        S = "https://10.0.2.2:21203"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: B1 wss resumption (1.3 PSK) ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{S}/w1.html"))
            ok = wait_beacon_re("w1", r"ws1=echo-ok,ws2=echo-ok", 180)
            print("B1 beacon w1:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s1 = b1.serial()
            kinds = resumed_kinds(s1)
            conns = tls_conns(21203)
            print(f"B1 resumed kinds={kinds} 21203 conns={conns}", flush=True)
            results.append(f"b1_resumed={kinds}")
            results.append(f"b1_21203_conns={conns}")
            # Page load (full) + ws1 + ws2: at least the two WS
            # handshakes must be resumed.
            checks.append(kinds.count("psk") >= 2)
            checks.append(sum(r for _, r in conns) >= 2)
            checks.append(conns[-1][1] == 1 if conns else False)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: B2 legacy 1.3 resumption ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.run_shell([
                ("tlsget 10.0.2.2 21205 /r13", "[TLSGET] ok", 120),
                ("tlsget 10.0.2.2 21205 /r13", "[TLSGET] ok", 120),
            ]))
            time.sleep(1)
            s2 = b2.serial_settled()
            kinds = resumed_kinds(s2)
            conns = tls_conns(21205)
            print(f"B2 resumed kinds={kinds} 21205 conns={conns} "
                  f"R13-OK x{count_pat(s2, 'R13-OK')} stored x{count_pat(s2, r'\[TLS\] ticket stored')}", flush=True)
            results.append(f"b2_resumed={kinds}")
            results.append(f"b2_21205_conns={conns}")
            checks.append(kinds == ["0", "psk"])
            checks.append([r for _, r in conns] == [0, 1])
            checks.append(count_pat(s2, "R13-OK") >= 2)
            checks.append(count_pat(s2, r"\[TLS\] ticket stored") >= 1)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: B3 1.2 session-ID resumption ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.run_shell([
                ("tlsget 10.0.2.2 21204 /r12", "[TLSGET] ok", 120),
                ("tlsget 10.0.2.2 21204 /r12", "[TLSGET] ok", 120),
            ]))
            time.sleep(1)
            s3 = b3.serial_settled()
            kinds = resumed_kinds(s3)
            conns = tls_conns(21204)
            print(f"B3 resumed kinds={kinds} 21204 conns={conns} "
                  f"R12-OK x{count_pat(s3, 'R12-OK')}", flush=True)
            results.append(f"b3_resumed={kinds}")
            results.append(f"b3_21204_conns={conns}")
            checks.append(kinds == ["0", "sid"])
            checks.append([r for _, r in conns] == [0, 1])
            checks.append(count_pat(s3, "R12-OK") >= 2)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: B4 0-RTT ----------------
        print("reset:", ctl("/reset"), flush=True)
        sserver = SServer0RTT()
        time.sleep(1)
        if sserver.proc.poll() is not None:
            raise SystemExit("s_server exited early -- see sserver.log")
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.run_shell([
                ("tlsget 10.0.2.2 21207 /early", "[TLSGET] ok", 120),
                ("tls0rtt on", "[TLS] 0rtt enabled", 30),
                ("tlsget 10.0.2.2 21207 /early", "[TLSGET] ok", 120),
                ("tls0rtt off", "[TLS] 0rtt disabled", 30),
            ]))
            time.sleep(1)
            s4 = b4.serial_settled()
            sslog = log_text(os.path.join(BASE, "sserver.log"))
            print(f"B4 0rtt sent x{count_pat(s4, r'\[TLS\] 0rtt sent')} "
                  f"accepted=1: {'[TLS] 0rtt accepted=1' in s4} "
                  f"EARLY-OK x{count_pat(s4, 'EARLY-OK')} "
                  f"early-data-logged: {'Early data received:' in sslog} "
                  f"feeder sent={sserver.sent}", flush=True)
            results.append(f"b4_0rtt_sent={count_pat(s4, r'\[TLS\] 0rtt sent')}")
            results.append(f"b4_accepted1={'[TLS] 0rtt accepted=1' in s4}")
            results.append(f"b4_early_log={'Early data received:' in sslog}")
            results.append(f"b4_feeder_sent={sserver.sent}")
            checks.append(count_pat(s4, r"\[TLS\] 0rtt sent") == 1)
            checks.append("[TLS] 0rtt accepted=1" in s4)
            checks.append(count_pat(s4, "EARLY-OK") >= 1)
            checks.append("Early data received:" in sslog)
            checks.append("GET /early" in sslog)
            checks.append(sserver.sent == 2)
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")
            if sserver is not None:
                sserver.stop()
                sserver = None

        # ---------------- boot5: B5 refuse + fallback ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.run_shell([
                ("tls clear", None, 0),
                ("tlsget 10.0.2.2 21203 /plain.html", "[TLSGET] ok", 120),
                ("tlsget 10.0.2.2 21206 /r13", "[TLSGET] ok", 120),
            ]))
            time.sleep(1)
            s5 = b5.serial_settled()
            kinds = resumed_kinds(s5)
            conns06 = tls_conns(21206)
            conns03 = tls_conns(21203)
            st = stats()
            print(f"B5 resumed kinds={kinds} 21203 conns={conns03} "
                  f"21206 conns={conns06} stored x{count_pat(s5, r'\[TLS\] ticket stored')} "
                  f"R13-OK x{count_pat(s5, 'R13-OK')} reused06={st.get('reused', {}).get('21206', 0)}", flush=True)
            results.append(f"b5_resumed={kinds}")
            results.append(f"b5_21203_conns={conns03}")
            results.append(f"b5_21206_conns={conns06}")
            checks.append(kinds == ["0", "0"])
            checks.append([r for _, r in conns03] == [0])
            checks.append([r for _, r in conns06] == [0])
            checks.append(st.get("reused", {}).get("21206", 0) == 0)
            checks.append(count_pat(s5, r"\[TLS\] ticket stored") >= 1)
            checks.append(count_pat(s5, "R13-OK") >= 1)
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5")

        # ---------------- boot6: B6 h2 resumption ----------------
        print("reset:", ctl("/reset"), flush=True)
        b6 = Boot("boot6", disk)
        try:
            checks.append(b6.open_browser())
            checks.append(b6.nav(f"{S}/h2.html"))
            ok = wait_beacon_re("h2", r"ok_len=\d+", 120)
            print("B6 beacon h2 #1:", ok, flush=True)
            checks.append(ok)
            print("B6 waiting out h2conn idle TTL (130 s wall)...", flush=True)
            time.sleep(130)
            checks.append(b6.nav(f"{S}/h2.html"))
            ok = wait_beacon_re("h2", r"ok_len=\d+", 120)
            # second beacon: count h2 beacons in the log
            nbeacon = len(re.findall(r"BEACON test=h2 result=ok_len=", req_log()))
            print(f"B6 beacon h2 #2: {ok} total h2 beacons={nbeacon}", flush=True)
            checks.append(ok and nbeacon >= 2)
            time.sleep(2)
            s6 = b6.serial()
            kinds = resumed_kinds(s6)
            conns = tls_conns(21203)
            print(f"B6 resumed kinds={kinds} 21203 conns={conns}", flush=True)
            results.append(f"b6_resumed={kinds}")
            results.append(f"b6_21203_conns={conns}")
            checks.append(kinds.count("psk") >= 1)
            checks.append(sum(r for _, r in conns) >= 1)
            checks.append(conns[-1][1] == 1 if conns else False)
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
        if sserver is not None:
            try:
                sserver.stop()
            except Exception:
                pass
        for s in servers:
            try:
                s.terminate()
            except Exception:
                pass


if __name__ == "__main__":
    main()
