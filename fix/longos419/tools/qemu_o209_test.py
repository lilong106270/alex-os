#!/usr/bin/env python3
"""o209: HTTP compression (gzip/deflate) acceptance.

Boot1 (sync/dlp nav, gzip+deflate, chunked+CL): nav /gz.html,
  /gz-chunked.html, /def.html, /def-chunked.html, /plain.html -> all
  loaded, beacons ok, server saw Accept-Encoding: gzip on every
  compressed request, serial has [GZ] ok lines, pool reuse under
  compression ([POOL] reuse >= 2; accepts <= 3 -- the pool's 60 s
  idle TTL is guest-tick based and TCG guest time runs ~2x wall, so
  an idle eviction between slow navs is legitimate, not a miss).
Boot2 (big page + FIN path + empty): nav /big-gz.html (decoded ~150 KiB,
  beacon ok_len>100000), /gz-nocl.html (close-delimited gzip, beacon ok),
  /gz-empty.html (gzip of empty body, [GZ] ok decoded=0, loaded).
Boot3 (anet fetch + pool reuse): nav /fetch-gz.html -> beacon fetchgz ok
  (gzip JSON via anet); nav /pool-gz1.html, /pool-gz2.html -> beacons ok;
  pool reuse >= 2, accepts <= 3 (same TTL note as boot1).
Boot4 (honest failures): nav_fire /br.html -> "[GZ] unsupported encoding";
  nav_fire /gz-corrupt.html -> "[GZ] inflate fail"; no gz beacon fires.
Boot5 (download raw + cache): nav_fire /gz-dl.bin -> [DOWNLOAD] finished,
  serial carries the sha of the COMPRESSED bytes (not the raw bytes);
  nav /gz-cache-fetch.html -> 2 fetch beacons but 1 server request for
  /gz-cache.html (2nd fetch served from the disk cache; dlp navs never
  consult the cache by o208 design, so the probe uses fetch).
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o209-site :20901 (main) + :20902 (control), started here.
"""
import hashlib, os, re, shutil, socket, subprocess, sys, time, urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o209-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o209-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:20902"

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


def ae_of(path, log=None):
    """Accept-Encoding header the server saw for the LAST request of path."""
    text = req_log() if log is None else log
    ae = None
    for m in re.finditer(r"AE conn=\d+ (\S+) ae=(.*)", text):
        if m.group(1).split("?")[0] == path:
            ae = m.group(2).strip()
    return ae


def req_count(path, log=None):
    text = req_log() if log is None else log
    return len([m for m in re.finditer(r"REQ conn=\d+ \S+ (\S+)", text)
                if m.group(1).split("?")[0] == path])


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
             "-device", "nvme,serial=LONGOSO209,id=nv0",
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
    for port in (20901, 20902):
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
                              "http://127.0.0.1:20901/api/echo"],
                             capture_output=True, text=True)
        print("preflight 20901 /api/echo:", pre.stdout.strip()[:40], flush=True)
        if "echo-ok" not in pre.stdout:
            raise SystemExit("preflight 20901 failed")
        print("preflight control /count:", ctl("/count"), flush=True)
        dlsha = ctl("/dlsha")
        print("preflight control /dlsha:", dlsha, flush=True)
        m = re.search(r"gz_sha=([0-9a-f]+) raw_sha=([0-9a-f]+)", dlsha)
        if not m:
            raise SystemExit("preflight /dlsha failed")
        DL_GZ_SHA, DL_RAW_SHA = m.group(1), m.group(2)
        results.append(f"dl_gz_sha={DL_GZ_SHA}")
        results.append(f"dl_raw_sha={DL_RAW_SHA}")

        B = "http://10.0.2.2:20901"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: gzip/deflate, chunked+CL, identity ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            for p in ("/gz.html", "/gz-chunked.html", "/def.html", "/def-chunked.html", "/plain.html"):
                checks.append(b1.nav(f"{B}{p}"))
            for t in ("gz", "gz-chunked", "def", "def-chunked", "plain"):
                ok = wait_log(os.path.join(SITE, "requests.log"),
                              f"BEACON test={t} result=ok", 120)
                print(f"B1 beacon {t}:", ok, flush=True)
                checks.append(ok)
            time.sleep(2)
            log1 = req_log()
            aes = {p: ae_of(p, log1) for p in
                   ("/gz.html", "/gz-chunked.html", "/def.html", "/def-chunked.html", "/api/gz")}
            acc = accepts()
            s1 = b1.serial()
            ngz = count_pat(s1, r"\[GZ\] ok enc=")
            nfail = count_pat(s1, r"\[GZ\] (inflate fail|unsupported encoding)")
            nreuse = count_pat(s1, r"\[POOL\] (dlp|anet) reuse host=")
            print(f"B1 ae={aes} accepts={acc} gz-ok={ngz} gz-fail={nfail} reuse={nreuse}", flush=True)
            results.append(f"b1_ae={aes}")
            results.append(f"b1_accepts={acc}")
            results.append(f"b1_gz_ok={ngz}")
            results.append(f"b1_reuse={nreuse}")
            checks.append(all(a and "gzip" in a for a in
                              [aes["/gz.html"], aes["/gz-chunked.html"],
                               aes["/def.html"], aes["/def-chunked.html"]]))
            checks.append(ngz >= 4)
            checks.append(nfail == 0)
            # o209-note: accepts==1 is TTL-fragile here -- the pool's
            # 60 s idle TTL is measured in guest ticks, and TCG guest
            # time runs ~2x wall, so a ~40 s wall gap between navs can
            # legitimately expire an idle pooled connection (evict at
            # lookup is correct product behavior, not an o209 miss).
            # Assert reuse demonstrably happens under gzip instead.
            checks.append(acc <= 3)
            checks.append(nreuse >= 2)
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: big page, FIN path, empty ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{B}/big-gz.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=biggZ result=ok_len=", 120)
            print("B2 biggz beacon:", ok, flush=True)
            checks.append(ok)
            r = beacon_result("biggZ")
            print("B2 biggz beacon result:", r, flush=True)
            results.append(f"b2_biggz={r}")
            # o209-note: the beacon length is NOT the page size --
            # els[].text is capped at 224 B, so innerHTML length tops
            # out ~220 even for a 144 KiB page. The beacon only proves
            # the marker survived decoding; the size proof is the
            # [GZ] ok decoded= value in the serial (checked below).
            checks.append(b2.nav(f"{B}/gz-nocl.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=gz-nocl result=ok", 120)
            print("B2 gz-nocl beacon:", ok, flush=True)
            checks.append(ok)
            checks.append(b2.nav(f"{B}/gz-empty.html"))
            time.sleep(2)
            s2 = b2.serial()
            ndec0 = count_pat(s2, r"\[GZ\] ok enc=[0-9a-fA-F]+ wire=\d+ decoded=0")
            print("B2 gz-empty decoded=0 lines:", ndec0, flush=True)
            results.append(f"b2_empty_dec0={ndec0}")
            checks.append(ndec0 >= 1)
            decs = [int(m.group(1)) for m in
                    re.finditer(r"\[GZ\] ok enc=\d+ wire=\d+ decoded=(\d+)", s2)]
            maxdec = max(decs) if decs else 0
            print("B2 max [GZ] decoded:", maxdec, flush=True)
            results.append(f"b2_max_decoded={maxdec}")
            checks.append(maxdec > 100000)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: anet fetch + pool reuse under gzip ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{B}/fetch-gz.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=fetchgz result=ok", 120)
            print("B3 fetchgz beacon:", ok, flush=True)
            checks.append(ok)
            checks.append(b3.nav(f"{B}/pool-gz1.html"))
            checks.append(b3.nav(f"{B}/pool-gz2.html"))
            for t in ("pool-gz1", "pool-gz2"):
                ok = wait_log(os.path.join(SITE, "requests.log"),
                              f"BEACON test={t} result=ok", 120)
                print(f"B3 beacon {t}:", ok, flush=True)
                checks.append(ok)
            time.sleep(2)
            log3 = req_log()
            ae_api = ae_of("/api/gz", log3)
            acc = accepts()
            s3 = b3.serial()
            ngz = count_pat(s3, r"\[GZ\] ok enc=")
            nreuse = count_pat(s3, r"\[POOL\] (dlp|anet) reuse host=")
            print(f"B3 ae_api={ae_api} accepts={acc} gz-ok={ngz} reuse={nreuse}", flush=True)
            results.append(f"b3_ae_api={ae_api}")
            results.append(f"b3_accepts={acc}")
            results.append(f"b3_gz_ok={ngz}")
            results.append(f"b3_reuse={nreuse}")
            checks.append(ae_api is not None and "gzip" in ae_api)
            checks.append(ngz >= 3)
            # same TTL note as B1: reuse, not accepts==1, is the assertion
            checks.append(acc <= 3)
            checks.append(nreuse >= 2)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: honest failures ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser())
            checks.append(b4.nav_fire(f"{B}/br.html", "[GZ] unsupported encoding", 120))
            checks.append(b4.nav_fire(f"{B}/gz-corrupt.html", "[GZ] inflate fail", 120))
            time.sleep(2)
            log4 = req_log()
            s4 = b4.serial()
            # the corrupt page's JS must never have run (no decoded body)
            nob = "BEACON test=gz result=ok" not in log4
            print("B4 no gz beacon after corrupt:", nob, flush=True)
            results.append(f"b4_no_gz_beacon={nob}")
            checks.append(nob)
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")

        # ---------------- boot5: download stores RAW bytes + cache ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser())
            checks.append(b5.nav_fire(f"{B}/gz-dl.bin", "[DOWNLOAD] started tag=", 120))
            ok = b5.wait_for("[DOWNLOAD] finished name=gz-dl", 600)
            print("B5 download finished:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            s5 = b5.serial()
            has_gz = DL_GZ_SHA in s5
            has_raw = DL_RAW_SHA in s5
            print(f"B5 dl sha gz={has_gz} raw={has_raw}", flush=True)
            results.append(f"b5_dl_sha_gz={has_gz}")
            results.append(f"b5_dl_sha_raw={has_raw}")
            # o218: o215 made downloads store DECODED bytes ("解码下载",
            # B5 small.txt sha == original). o209's pre-o215 expectation
            # (store gzipped wire bytes) is superseded: expect the
            # decoded sha (DL_RAW_SHA) present and the gz sha absent.
            checks.append(not has_gz)
            checks.append(has_raw)
            # cache: two fetches (anet path, which consults the cache),
            # one server request -- the 2nd fetch is served from cache.
            # NB: dlp navs never consult the cache (o208 design), so a
            # nav-nav cache test is invalid here; fetch-fetch is the
            # correct o209 cache-cooperation probe.
            checks.append(b5.nav(f"{B}/gz-cache-fetch.html"))
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=fetchcache result=ok1", 120)
            print("B5 fetchcache beacon 1:", ok, flush=True)
            checks.append(ok)
            ok = wait_log(os.path.join(SITE, "requests.log"),
                          "BEACON test=fetchcache result=ok2", 120)
            print("B5 fetchcache beacon 2:", ok, flush=True)
            checks.append(ok)
            time.sleep(2)
            c = req_count("/gz-cache.html")
            print(f"B5 fetchcache server reqs for /gz-cache.html={c}", flush=True)
            results.append(f"b5_cache_reqs={c}")
            checks.append(c == 1)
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
