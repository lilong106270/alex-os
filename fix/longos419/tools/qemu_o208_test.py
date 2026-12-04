#!/usr/bin/env python3
"""o208: DNS cache + prefetch + CNAME chains (run3, in-guest DNS).

The sandbox blocks all host-side UDP, so no DNS answer can ever
reach the guest from outside (run1: fake DNS on 10.0.2.2:53 saw 0
queries; run2: the default slirp DNS 10.0.2.3 also timed out --
28/31, only the positive-path assertions failed). The DNS server
now runs INSIDE the guest (tools/dnssrv.c, LX UDP socket bound to
:53, fork-daemonized via `lxrun /dnssrv`, answering through the
guest's UDP loopback). Each boot sets `dns 127.0.0.1` before
opening the browser. Wire queries are counted by the server
itself: one "DNSQ <qname>" line per query on the guest serial log.

Boot1 (cache hit): nav h1.test:20801/r1.html, then h1.test:20803/r1.html
  (a different port forces a fresh DNS lookup past the o207 pool,
  which reuses a pooled connection per origin and skips DNS), then
  h1.test:20801/r1.html again -> DNSQ h1 == 1, serial [DNS] hit >= 1,
  HTTP accepts == 2.
Boot2 (TTL expiry): nav h3.test:20801/r1.html (TTL 2 s) -> DNSQ == 1;
  sleep 15 s wall; nav h3.test:20803/r1.html -> DNSQ == 2,
  [DNS] miss x2.
Boot3 (negative cache): nav bad.test (NXDOMAIN, nav fails) -> DNSQ
  == 1; nav again -> DNSQ == 2 (the 30 s neg TTL expires across
  the ~41 s wall gap between the two navs -- the nav_once budget
  dominates -- so the second nav re-queries, proving neg expiry
  too). Each nav resolves 4 times (1 wire + 3 neg hits), so
  serial [DNS] neg >= 6, store_neg == 2.
Boot4 (prefetch): nav h1.test/prefetch.html (has <link
  rel=dns-prefetch href="//h2.test:20801/r2.html">) -> server sees
  1 query for h2 (pump filled the cache); nav h2.test/r2.html ->
  DNSQ for h2 still 1, [DNS] prefetch >= 1.
Boot5 (CNAME): nav alias.test/r1.html -> ok, DNSQ alias == 1,
  DNSQ h1 == 0 (same-packet CNAME+A); nav alias2.test/r1.html
  -> ok, DNSQ alias2 == 1, DNSQ h2 == 1 (cross-packet hop).
Boot6 (eviction): nav h1.test/evict.html (JS sequential fetch of
  /api/x on e1..e17, then beacon evict ok17) -> nav
  e1.test:20803/r1.html (a fresh port, past the pool) -> DNSQ e1 == 2
  (evicted from the 16-entry cache), e17 == 1, serial [DNS] evict
  host=e1.test present.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o208-site (http :20801 + ctl :20802), started here.
"""
import os, re, shutil, socket, subprocess, sys, time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run3"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o208-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o208-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:20802"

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
    m = re.search(r"accepts=(\d+)", ctl("/accepts"))
    return int(m.group(1)) if m else -1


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
             "-device", "nvme,serial=LONGOSO208,id=nv0",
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
        if shell_pre and any("dnssrv" in c for c in shell_pre):
            ok = self.wait_for("DNSSRV ready", 30)
            print(f"{self.name} dnssrv ready:", ok, flush=True)
            if not ok:
                return False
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

    def nav_once(self, url, budget=25):
        """Single navigation attempt; returns True iff the page loaded.
        For expected-failure navigations (NXDOMAIN)."""
        m = len(self.serial())
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(2)
        print(f"{self.name} nav_once {url}: loaded={ok}", flush=True)
        return ok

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


def wait_serial(boot, needle, timeout):
    return boot.wait_for(needle, timeout)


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


def dnsq(serial_text, name):
    """Wire queries for one qname, as counted by the in-guest DNS server."""
    return len(re.findall(r"^DNSQ " + re.escape(name) + r"$", serial_text, re.M))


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


def guard_port(port, proto="tcp"):
    try:
        out = subprocess.run(["ss", "-ltnp" if proto == "tcp" else "-lunp",
                              f"sport = :{port}"],
                             capture_output=True, text=True, timeout=10).stdout
        for m in re.finditer(r"pid=(\d+)", out):
            pid = int(m.group(1))
            try:
                cmd = open(f"/proc/{pid}/cmdline", "rb").read().decode("utf-8", "replace")
            except OSError:
                cmd = ""
            if "o208-site/server.py" in cmd:
                print(f"guard: killing stale o208 server pid={pid} on port {port}", flush=True)
                try:
                    os.kill(pid, 15)
                except OSError:
                    pass
            else:
                print(f"guard: port {port} held by pid={pid} ({cmd[:60]}), NOT ours", flush=True)
    except Exception as e:
        print(f"guard ss port {port}: {e}", flush=True)


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    for port in (20801, 20802, 20803):
        guard_port(port, "tcp")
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
                              "http://127.0.0.1:20801/api/echo"],
                             capture_output=True, text=True)
        print("preflight 20801 /api/echo:", pre.stdout.strip()[:40], flush=True)
        if "echo-ok" not in pre.stdout:
            raise SystemExit("preflight 20801 failed")
        print("preflight control /accepts:", ctl("/accepts"), flush=True)
        if not os.path.exists("/tmp/dnssrvbin"):
            raise SystemExit("preflight /tmp/dnssrvbin missing -- rebuild tools/dnssrv.c")

        B = "http://10.0.2.2:20801"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"
        DNS_PRE = ["lxrun /dnssrv", "dns 127.0.0.1"]

        # ---------------- boot1: cache hit, 2 ports, 1 DNS query ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser(shell_pre=DNS_PRE))
            checks.append(b1.nav("http://h1.test:20801/r1.html"))
            checks.append(b1.nav("http://h1.test:20803/r1.html"))
            checks.append(b1.nav("http://h1.test:20801/r1.html"))
            time.sleep(2)
            q1 = dnsq(b1.serial(), "h1.test")
            acc = accepts()
            s1 = b1.serial()
            nhit = count_pat(s1, r"\[DNS\] hit host=h1\.test")
            nmiss = count_pat(s1, r"\[DNS\] miss host=h1\.test")
            print(f"B1 dnsq_h1={q1} accepts={acc} dns_hit={nhit} dns_miss={nmiss}", flush=True)
            results.append(f"b1_dnsq_h1={q1}")
            results.append(f"b1_accepts={acc}")
            results.append(f"b1_dns_hit={nhit}")
            results.append(f"b1_dns_miss={nmiss}")
            checks.append(q1 == 1)
            checks.append(nhit >= 1)
            checks.append(nmiss == 1)
            checks.append(acc == 2)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: TTL expiry (h3 TTL 2 s) ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser(shell_pre=DNS_PRE))
            checks.append(b2.nav("http://h3.test:20801/r1.html"))
            time.sleep(2)
            q1 = dnsq(b2.serial(), "h3.test")
            print(f"B2 dnsq_h3 after first nav: {q1}", flush=True)
            checks.append(q1 == 1)
            time.sleep(15)
            checks.append(b2.nav("http://h3.test:20803/r1.html"))
            time.sleep(2)
            q2 = dnsq(b2.serial(), "h3.test")
            s2 = b2.serial()
            nmiss = count_pat(s2, r"\[DNS\] miss host=h3\.test")
            print(f"B2 dnsq_h3 after second nav: {q2} dns_miss={nmiss}", flush=True)
            results.append(f"b2_dnsq_h3_first={q1}")
            results.append(f"b2_dnsq_h3_second={q2}")
            results.append(f"b2_dns_miss={nmiss}")
            checks.append(q2 == 2)
            checks.append(nmiss == 2)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: negative cache (bad.test NXDOMAIN) ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser(shell_pre=DNS_PRE))
            ok = b3.nav_once("http://bad.test:20801/r1.html", budget=25)
            print(f"B3 first bad nav loaded (expect False): {ok}", flush=True)
            checks.append(ok is False)
            time.sleep(2)
            q1 = dnsq(b3.serial(), "bad.test")
            print(f"B3 dnsq_bad after first nav: {q1}", flush=True)
            checks.append(q1 == 1)
            ok = b3.nav_once("http://bad.test:20801/r1.html", budget=25)
            print(f"B3 second bad nav loaded (expect False): {ok}", flush=True)
            checks.append(ok is False)
            time.sleep(2)
            q2 = dnsq(b3.serial(), "bad.test")
            s3 = b3.serial()
            nneg = count_pat(s3, r"\[DNS\] neg host=bad\.test")
            nstore_neg = count_pat(s3, r"\[DNS\] store host=bad\.test neg")
            print(f"B3 dnsq_bad after second nav: {q2} dns_neg={nneg} store_neg={nstore_neg}", flush=True)
            results.append(f"b3_dnsq_bad_first={q1}")
            results.append(f"b3_dnsq_bad_second={q2}")
            results.append(f"b3_dns_neg={nneg}")
            results.append(f"b3_store_neg={nstore_neg}")
            checks.append(q2 == 2)
            checks.append(nneg >= 6)
            checks.append(nstore_neg == 2)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: dns-prefetch ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser(shell_pre=DNS_PRE))
            checks.append(b4.nav("http://h1.test:20801/prefetch.html"))
            ok = wait_serial(b4, "DNSQ h2.test", 60)
            print(f"B4 prefetch h2 query seen: {ok}", flush=True)
            checks.append(ok)
            time.sleep(2)
            q1 = dnsq(b4.serial(), "h2.test")
            checks.append(b4.nav("http://h2.test:20801/r2.html"))
            time.sleep(2)
            q2 = dnsq(b4.serial(), "h2.test")
            s4 = b4.serial()
            npf = count_pat(s4, r"\[DNS\] prefetch host=h2\.test ok")
            nhit = count_pat(s4, r"\[DNS\] hit host=h2\.test")
            print(f"B4 dnsq_h2 prefetch={q1} after_nav={q2} prefetch_ok={npf} hit={nhit}", flush=True)
            results.append(f"b4_dnsq_h2_prefetch={q1}")
            results.append(f"b4_dnsq_h2_after_nav={q2}")
            results.append(f"b4_prefetch_ok={npf}")
            results.append(f"b4_dns_hit_h2={nhit}")
            checks.append(q1 == 1)
            checks.append(q2 == 1)
            checks.append(npf >= 1)
            checks.append(nhit >= 1)
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")

        # ---------------- boot5: CNAME same-packet + cross-packet ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser(shell_pre=DNS_PRE))
            checks.append(b5.nav("http://alias.test:20801/r1.html"))
            time.sleep(2)
            qa = dnsq(b5.serial(), "alias.test")
            qh1 = dnsq(b5.serial(), "h1.test")
            print(f"B5 dnsq alias={qa} h1={qh1}", flush=True)
            results.append(f"b5_dnsq_alias={qa}")
            results.append(f"b5_dnsq_h1={qh1}")
            checks.append(qa == 1)
            checks.append(qh1 == 0)
            checks.append(b5.nav("http://alias2.test:20801/r1.html"))
            time.sleep(2)
            qa2 = dnsq(b5.serial(), "alias2.test")
            qh2 = dnsq(b5.serial(), "h2.test")
            s5 = b5.serial()
            print(f"B5 dnsq alias2={qa2} h2={qh2}", flush=True)
            results.append(f"b5_dnsq_alias2={qa2}")
            results.append(f"b5_dnsq_h2={qh2}")
            checks.append(qa2 == 1)
            checks.append(qh2 == 1)
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5")

        # ---------------- boot6: cache eviction (17 hosts, 16 slots) ----------------
        print("reset:", ctl("/reset"), flush=True)
        b6 = Boot("boot6", disk)
        try:
            checks.append(b6.open_browser(shell_pre=DNS_PRE))
            checks.append(b6.nav("http://h1.test:20801/evict.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=evict result=ok17", 300)
            print("B6 evict beacon:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            qe1_before = dnsq(b6.serial(), "e1.test")
            qe17 = dnsq(b6.serial(), "e17.test")
            print(f"B6 dnsq e1 before re-nav: {qe1_before} e17: {qe17}", flush=True)
            checks.append(qe1_before == 1)
            checks.append(qe17 == 1)
            checks.append(b6.nav("http://e1.test:20803/r1.html"))
            time.sleep(2)
            qe1_after = dnsq(b6.serial(), "e1.test")
            s6 = b6.serial()
            nevict = count_pat(s6, r"\[DNS\] evict host=e1\.test")
            print(f"B6 dnsq e1 after re-nav: {qe1_after} evict_e1={nevict}", flush=True)
            results.append(f"b6_dnsq_e1_before={qe1_before}")
            results.append(f"b6_dnsq_e1_after={qe1_after}")
            results.append(f"b6_dnsq_e17={qe17}")
            results.append(f"b6_evict_e1={nevict}")
            checks.append(qe1_after == 2)
            checks.append(nevict >= 1)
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
