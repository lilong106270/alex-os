#!/usr/bin/env python3
"""o213: P-384 anchoring + OCSP stapling + HSTS.

Boot1 (B1 1.3 P-384 + good staple): shell tlsget 10.0.2.2 21303 /p384
  -> [TLSGET] ok, body P384-OK. The s_server is forced -groups P-384,
  so a successful handshake proves both the P-384 ECDHE exchange and
  the P-384 certificate / CertificateVerify (0x0503) verification.
Boot2 (B2 1.2 P-384 + good staple): shell tlsget 10.0.2.2 21304 /r12p384
  -> [TLSGET] ok, body R12P384-OK (TLS 1.2 SKE group 0x0018 + CKE
  P-384 branch).
Boot3 (B3 1.3 P-384 + EXPIRED staple): shell tlsget 10.0.2.2 21305 /exp
  -> [TLSGET] fail ocsp, no body, no GET in the s_server log
  (fail-closed on a stapled-but-invalid response).
Boot4 (B4 1.3 P-384 + NO staple): shell tlsget 10.0.2.2 21306 /nostaple
  -> [TLSGET] ok, body NOSTAPLE-OK (stapling is optional).
Boot5a (B5a HSTS store): browser nav https://10.0.2.2:21308/hsts ->
  loaded; sleep so the table flushes to /WEBDATA/HSTS.DB on the
  shared data disk.
Boot5b (B5b HSTS load + upgrade): shell `hsts` shows the persisted
  entry (10.0.2.2 max-age=31536000 includeSubDomains=1); browser nav
  http://10.0.2.2:21308/hsts -> loaded via https: serial shows the
  [HSTS] upgrade line, station shows TLS /hsts x2 total and
  PLAIN-REQ x0.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o213-site :21301 (plain http + beacon) + :21302 (control) +
  :21308 (sniffing TLS/plain) + s_server :21303/:21304/:21305/:21306
  (harness-managed, -groups P-384, -status_file as listed above).
  Started here with the system python3 (no hpack needed).
"""
import os, re, shutil, socket, subprocess, sys, threading, time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o213-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o213-site")
TLS_DIR = os.path.expanduser("~/workspace/.scratch-o61/o213-tls")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21302"

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


def ctl(path):
    try:
        with urllib.request.urlopen(CTL + path, timeout=10) as r:
            return r.read().decode().strip()
    except Exception as e:
        return f"ERR {e}"


def req_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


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
             "-device", "nvme,serial=LONGOSO213,id=nv0",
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
        1.5 s when marker is None)."""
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


class SServerFeed:
    """openssl s_server on one port, forced -groups P-384. Feeds one
    HTTP response per echoed GET request (o212 SServer0RTT pattern):
    the s_server log shows each request as a line-anchored GET; the
    feeder writes the response to the server's stdin. stdin is a PIPE
    held open by this harness -- that is what keeps s_server alive
    (stdin EOF makes it exit)."""
    def __init__(self, port, path, body, tls12=False, status_file=None):
        self.port = port
        self.path = path
        self.body = body
        self.logpath = os.path.join(BASE, f"sserver-{port}.log")
        self.logf = open(self.logpath, "w", buffering=1)
        args = ["stdbuf", "-o0", "openssl", "s_server", "-accept", str(port),
                "-cert", os.path.join(TLS_DIR, "leaf384-chain.pem"),
                "-key", os.path.join(TLS_DIR, "leaf384-key.pem"),
                "-tls1_2" if tls12 else "-tls1_3",
                "-groups", "P-384", "-naccept", "4"]
        if status_file:
            args += ["-status_file", os.path.join(TLS_DIR, status_file)]
        self.proc = subprocess.Popen(args, stdin=subprocess.PIPE,
                                     stdout=self.logf, stderr=subprocess.STDOUT)
        self.resp = (b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                     b"Content-Length: " + str(len(body)).encode() +
                     b"\r\nConnection: close\r\n\r\n" + body)
        self.sent = 0
        self.stop_flag = threading.Event()
        self.thread = threading.Thread(target=self._feed, daemon=True)
        self.thread.start()
        print(f"s_server :{port} pid={self.proc.pid} path={path} "
              f"tls={'1.2' if tls12 else '1.3'} staple={status_file}", flush=True)

    def _feed(self):
        while not self.stop_flag.is_set():
            try:
                text = open(self.logpath, "rb").read().decode("utf-8", "replace")
            except OSError:
                text = ""
            n = len(re.findall(r"(?m)^GET " + re.escape(self.path) + r"\b", text))
            while self.sent < min(n, 4):
                try:
                    self.proc.stdin.write(self.resp)
                    self.proc.stdin.flush()
                except (BrokenPipeError, OSError) as e:
                    print(f"s_server :{self.port} feed write failed: {e}", flush=True)
                    return
                self.sent += 1
                print(f"s_server :{self.port} feed: response #{self.sent} sent", flush=True)
            if self.proc.poll() is not None:
                return
            time.sleep(0.2)

    def log(self):
        return log_text(self.logpath)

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
    for port in (21301, 21302, 21303, 21304, 21305, 21306, 21308):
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
    feeds = []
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
                              "http://127.0.0.1:21301/plain.html"],
                             capture_output=True, text=True)
        print("preflight 21301 /plain.html:", pre.stdout.strip()[:40], flush=True)
        if "PLAIN-OK" not in pre.stdout:
            raise SystemExit("preflight 21301 failed")
        print("preflight control /count:", ctl("/count"), flush=True)

        feeds.append(SServerFeed(21303, "/p384", b"P384-OK", status_file="ocsp_good.der"))
        feeds.append(SServerFeed(21304, "/r12p384", b"R12P384-OK", tls12=True, status_file="ocsp_good.der"))
        feeds.append(SServerFeed(21305, "/exp", b"EXP-OK", status_file="ocsp_expired.der"))
        feeds.append(SServerFeed(21306, "/nostaple", b"NOSTAPLE-OK"))
        time.sleep(1)
        for f in feeds:
            if f.proc.poll() is not None:
                raise SystemExit(f"s_server :{f.port} exited early -- see {f.logpath}")

        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: B1 1.3 P-384 + good staple ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.run_shell([
                ("tlsget 10.0.2.2 21303 /p384", "[TLSGET] ok", 120),
            ]))
            time.sleep(1)
            s1 = b1.serial_settled()
            print(f"B1 P384-OK x{count_pat(s1, 'P384-OK')} "
                  f"fail-ocsp: {'fail ocsp' in s1} feeder sent={feeds[0].sent} "
                  f"GET in sslog: {'GET /p384' in feeds[0].log()}", flush=True)
            results.append(f"b1_p384_ok={count_pat(s1, 'P384-OK')}")
            results.append(f"b1_feeder_sent={feeds[0].sent}")
            checks.append(count_pat(s1, "P384-OK") >= 1)
            checks.append("fail ocsp" not in s1)
            checks.append("GET /p384" in feeds[0].log())
            checks.append(feeds[0].sent >= 1)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: B2 1.2 P-384 + good staple ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.run_shell([
                ("tlsget 10.0.2.2 21304 /r12p384", "[TLSGET] ok", 120),
            ]))
            time.sleep(1)
            s2 = b2.serial_settled()
            print(f"B2 R12P384-OK x{count_pat(s2, 'R12P384-OK')} "
                  f"fail-ocsp: {'fail ocsp' in s2} feeder sent={feeds[1].sent} "
                  f"GET in sslog: {'GET /r12p384' in feeds[1].log()}", flush=True)
            results.append(f"b2_r12p384_ok={count_pat(s2, 'R12P384-OK')}")
            results.append(f"b2_feeder_sent={feeds[1].sent}")
            checks.append(count_pat(s2, "R12P384-OK") >= 1)
            checks.append("fail ocsp" not in s2)
            checks.append("GET /r12p384" in feeds[1].log())
            checks.append(feeds[1].sent >= 1)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: B3 1.3 P-384 + EXPIRED staple ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.run_shell([
                ("tlsget 10.0.2.2 21305 /exp", "[TLSGET] fail ocsp", 120),
            ]))
            time.sleep(1)
            s3 = b3.serial_settled()
            print(f"B3 fail-ocsp: {'[TLSGET] fail ocsp' in s3} "
                  f"EXP-OK x{count_pat(s3, 'EXP-OK')} "
                  f"GET in sslog: {'GET /exp' in feeds[2].log()} "
                  f"feeder sent={feeds[2].sent}", flush=True)
            results.append(f"b3_fail_ocsp={'[TLSGET] fail ocsp' in s3}")
            results.append(f"b3_exp_ok={count_pat(s3, 'EXP-OK')}")
            results.append(f"b3_feeder_sent={feeds[2].sent}")
            checks.append("[TLSGET] fail ocsp" in s3)
            checks.append(count_pat(s3, "EXP-OK") == 0)
            checks.append("GET /exp" not in feeds[2].log())
            checks.append(feeds[2].sent == 0)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: B4 1.3 P-384 + NO staple ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.run_shell([
                ("tlsget 10.0.2.2 21306 /nostaple", "[TLSGET] ok", 120),
            ]))
            time.sleep(1)
            s4 = b4.serial_settled()
            print(f"B4 NOSTAPLE-OK x{count_pat(s4, 'NOSTAPLE-OK')} "
                  f"fail-ocsp: {'fail ocsp' in s4} feeder sent={feeds[3].sent} "
                  f"GET in sslog: {'GET /nostaple' in feeds[3].log()}", flush=True)
            results.append(f"b4_nostaple_ok={count_pat(s4, 'NOSTAPLE-OK')}")
            results.append(f"b4_feeder_sent={feeds[3].sent}")
            checks.append(count_pat(s4, "NOSTAPLE-OK") >= 1)
            checks.append("fail ocsp" not in s4)
            checks.append("GET /nostaple" in feeds[3].log())
            checks.append(feeds[3].sent >= 1)
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")

        # ---------------- boot5a: B5a HSTS store ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5a = Boot("boot5a", disk)
        try:
            checks.append(b5a.open_browser())
            checks.append(b5a.nav("https://10.0.2.2:21308/hsts"))
            # let the HSTS flush points run (beat pump) before power-off
            print("B5a sleeping 10 s for HSTS flush...", flush=True)
            time.sleep(10)
            s5a = b5a.serial()
            print(f"B5a HSTS-OK in serial: {'HSTS-OK' in s5a} "
                  f"note line: {'[HSTS] note' in s5a}", flush=True)
            results.append(f"b5a_hsts_ok={'[HSTS] note' in s5a}")
            checks.append("[HSTS] note" in s5a)
            check_stk_halt("B5a", s5a, checks, results)
        finally:
            b5a.stop()
            snapshot_requests("boot5a")

        # ---------------- boot5b: B5b HSTS load + upgrade ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5b = Boot("boot5b", disk)
        try:
            checks.append(b5b.run_shell([
                ("hsts", "[HSTS] entries=", 30),
            ]))
            time.sleep(1)
            s5b_pre = b5b.serial_settled()
            m = re.search(r"\[HSTS\] 10\.0\.2\.2 max-age=31536000 includeSubDomains=1", s5b_pre)
            print(f"B5b persisted entry in serial: {bool(m)}", flush=True)
            results.append(f"b5b_persisted={bool(m)}")
            checks.append(bool(m))
            checks.append(b5b.open_browser())
            checks.append(b5b.nav("http://10.0.2.2:21308/hsts"))
            time.sleep(2)
            s5b = b5b.serial()
            up = "[HSTS] upgrade http://10.0.2.2:21308/hsts -> https://10.0.2.2:21308/hsts" in s5b
            log = req_log()
            n_tls_hsts = len(re.findall(r"REQ conn=\d+ GET /hsts tls=True", log))
            n_plain = len(re.findall(r"PLAIN-REQ", log))
            print(f"B5b upgrade line: {up} TLS /hsts total={n_tls_hsts} "
                  f"PLAIN-REQ total={n_plain}", flush=True)
            results.append(f"b5b_upgrade={up}")
            results.append(f"b5b_tls_hsts={n_tls_hsts}")
            results.append(f"b5b_plain_req={n_plain}")
            checks.append(up)
            # o213-fix: the station log is reset before boot5b, so the
            # B5b-local TLS /hsts count is 1 (the upgraded nav);
            # the cumulative 2 (B5a https + B5b upgraded) is visible
            # across the boot5a + boot5b snapshots.
            checks.append(n_tls_hsts == 1)
            checks.append(n_plain == 0)
            check_stk_halt("B5b", s5b, checks, results)
        finally:
            b5b.stop()
            snapshot_requests("boot5b")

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
        for f in feeds:
            try:
                f.stop()
            except Exception:
                pass
        for s in servers:
            try:
                s.terminate()
            except Exception:
                pass


if __name__ == "__main__":
    main()
