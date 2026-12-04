#!/usr/bin/env python3
"""o216: Cookie + cache modernisation + lazy stream slots.

Boots (one shared ext2-data.raw disk, cookie jar persists across boots):
  boot1  k1 cookie matrix (HttpOnly/expiry/Path/Domain/SameSite storage+reject/
         document.cookie) -> k2b top-level nav (same-site): server log must
         show lax AND strict both sent on the top-level GET.
  boot2  k1s over https (Secure / SameSite=None+Secure / XHR / https cache)
         -> http k2b: server log must show sec/nss NOT sent over http.
  boot3  k3 cache matrix (maxage/etag/lastmod/vary/nostore/expires/private/
         public/nocache) + server request-count verification.
  boot4  k4 lazy streams: 40 kept fetches, never touching .body, then .text()
         + a 1 MiB .body stream read.
Single host 10.0.2.2 (see o216-site/server.py header: no second site is
reachable from the guest in this sandbox, so SameSite cross-site FETCH/NAV
withholding and host-only-vs-Domain cross-host are recorded gaps; the
stepping-stone idea is dead too -- guest DNS is broken in this sandbox,
example.com/baidu both resolve negative, see run1 serial).
Page JS must stay FLAT (run1 lesson): the k1 page died with
"[JS] EXCEPTION: InternalError: stack overflow" from a 5-deep synchronous
call chain (seq->nx->step->setc->enc) during page-load eval; the tiny k2b
page (one top-level fetch) beaconed fine in the same run.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o216-site :21601 (http) + :21602 (https) + :21603 (control).
"""
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o216-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o216-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21603"
B = "http://10.0.2.2:21601"
BS = "https://10.0.2.2:21602"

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


def req_lines():
    return req_log().splitlines()


def beacon_results(log, test):
    # o216 run3 lesson: the server writes "BEACON HH:MM:SS test=... " (with
    # a timestamp), so the o215 regex "BEACON test=" never matched.
    return re.findall(r"BEACON \S+ test=%s result=(\S+)" % re.escape(test), log)


def wait_beacon(test, timeout=120):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        rs = beacon_results(req_log(), test)
        if rs:
            return rs
        time.sleep(1)
    return []


def wait_beacon_new(test, prev_count, timeout=120):
    """Wait until the beacon count for `test` exceeds prev_count."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        rs = beacon_results(req_log(), test)
        if len(rs) > prev_count:
            return rs
        time.sleep(1)
    return beacon_results(req_log(), test)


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
             "-device", "nvme,serial=LONGOSO216,id=nv0",
             "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
             "-device", "virtio-gpu-pci",
             "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
             "-netdev", "user,id=n0",
             "-device", "rtl8139,netdev=n1",
             "-netdev", "user,id=n1",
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


def parse_tags(result):
    """'a:ok,b:FAIL:detail,c:ok' -> {a: 'ok', b: 'FAIL:detail', c: 'ok'}."""
    out = {}
    if not result:
        return out
    for part in result.split(","):
        if ":" not in part:
            continue
        k, v = part.split(":", 1)
        out[k] = v
    return out


def check_tags(name, result, expected, checks, results):
    tags = parse_tags(result)
    print(f"{name} tags: {tags}", flush=True)
    results.append(f"{name.lower()}_tags={result}")
    for tag in expected:
        ok = tags.get(tag) == "ok"
        checks.append(ok)
        if not ok:
            print(f"{name} FAIL tag {tag}: {tags.get(tag)}", flush=True)


def check_beacon(name, test, expected, checks, results, timeout=120):
    rs = wait_beacon(test, timeout)
    print(f"{name} beacon {test}: {rs}", flush=True)
    if not rs:
        checks.append(False)
        results.append(f"{name.lower()}_{test}=MISSING")
        return []
    check_tags(name, rs[0], expected, checks, results)
    return rs


def k2b_cookie_lines(lines, since=0):
    """GET /k2b.html REQ lines (port 21601) at/after line index `since`
    -> list of Cookie headers."""
    out = []
    for line in lines[since:]:
        m = re.search(r"REQ \S+ port=21601 GET /k2b\.html 200 Cookie:\[([^\]]*)\]", line)
        if m:
            out.append(m.group(1))
    return out


def cache_req_lines(lines, port):
    """[(path, status, inm, ims)] for /cache/* GETs on the given port."""
    out = []
    for line in lines:
        m = re.search(r"REQ \S+ port=%s GET (/cache/\S+) (\d+) Cookie:\[[^\]]*\] INM:\[([^\]]*)\] IMS:\[([^\]]*)\]" % port, line)
        if m:
            out.append((m.group(1), int(m.group(2)), m.group(3), m.group(4)))
    return out


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    for port in (21601, 21602, 21603):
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
                              "http://127.0.0.1:21601/k1.html"],
                             capture_output=True, text=True)
        print("preflight 21601 /k1.html:", "k1" in pre.stdout, flush=True)
        if "k1" not in pre.stdout:
            raise SystemExit("preflight 21601 failed")
        meta = ctl("/meta")
        print("preflight /meta:", meta, flush=True)
        try:
            meta_j = json.loads(meta)
            checks.append(meta_j.get("small") == 1024 and meta_j.get("big") == 1048576)
        except Exception as e:
            print("preflight /meta parse:", e, flush=True)
            checks.append(False)

        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        K1_TAGS = ["httponly-hidden", "httponly-wire", "maxage0", "maxage3600",
                   "expires-past", "expires-future", "path-a", "path-b",
                   "path-foobar", "path-foobar2", "domain-self",
                   "domain-foreign", "domain-suffix", "domain-suffix-no",
                   "samesite-lax-stored", "samesite-strict-stored",
                   "samesite-none-reject", "js-set", "js-read"]
        K1S_TAGS = ["secure-https", "secure-visible", "none-secure",
                    "xhr-cookie", "https-cache"]
        K3_TAGS = ["maxage", "etag", "lastmod", "vary", "nostore", "expires",
                   "private", "public", "nocache"]

        # ---------------- boot1: k1 matrix + k2b top-level nav ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{B}/k1.html"))
            check_beacon("K1", "k1", K1_TAGS, checks, results, timeout=480)
            # No stepping stone: guest DNS is dead in this sandbox (run1:
            # example.com/baidu both resolve negative), and no second site
            # is reachable, so the SameSite cross-site nav check is a
            # recorded gap. k2b here verifies the same-site top-level GET
            # sends both Lax and Strict cookies (top_level=true path).
            n_k2b = len(beacon_results(req_log(), "k2b"))
            n_req_k2b = len(req_lines())
            checks.append(b1.nav(f"{B}/k2b.html"))
            rs = wait_beacon_new("k2b", n_k2b, 180)
            print("K2B beacon after boot1 nav:", rs, flush=True)
            checks.append(len(rs) > n_k2b)
            ck_lines = k2b_cookie_lines(req_lines(), since=n_req_k2b)
            print("K2B http GET Cookie lines:", ck_lines, flush=True)
            results.append(f"k2b_boot1_cookie={ck_lines[-1] if ck_lines else None}")
            if ck_lines:
                last = ck_lines[-1]
                checks.append("lax=1" in last)
                checks.append("strict=1" in last)
            else:
                checks.append(False)
                checks.append(False)
            s1 = b1.serial_settled()
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: k1s https + http k2b (Secure withheld) ----------------
        n_req_b2 = len(req_lines())
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{BS}/k1s.html", budget=120))
            check_beacon("K1S", "k1s", K1S_TAGS, checks, results, timeout=300)
            n_k2b = len(beacon_results(req_log(), "k2b"))
            n_req_k2b = len(req_lines())
            checks.append(b2.nav(f"{B}/k2b.html"))
            rs = wait_beacon_new("k2b", n_k2b, 180)
            print("K2B beacon after boot2 nav:", rs, flush=True)
            checks.append(len(rs) > n_k2b)
            ck_lines = k2b_cookie_lines(req_lines(), since=n_req_k2b)
            print("K2B http GET Cookie lines:", ck_lines, flush=True)
            results.append(f"k2b_boot2_cookie={ck_lines[-1] if ck_lines else None}")
            if ck_lines:
                last = ck_lines[-1]
                checks.append("sec=1" not in last)
                checks.append("nss=1" not in last)
            else:
                checks.append(False)
                checks.append(False)
            # https cache: exactly one GET /cache/maxage on port 21602
            # (the second fetch in k1s must be a fresh hit).
            https_cache = [c for c in cache_req_lines(req_lines()[n_req_b2:], "21602")
                           if c[0] == "/cache/maxage"]
            print("https /cache/maxage requests:", https_cache, flush=True)
            results.append(f"https_cache_maxage={https_cache}")
            checks.append(len(https_cache) == 1)
            s2 = b2.serial_settled()
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: k3 cache matrix ----------------
        n_req_b3 = len(req_lines())
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{B}/k3.html"))
            check_beacon("K3", "k3", K3_TAGS, checks, results, timeout=480)
            lines = req_lines()[n_req_b3:]
            creqs = cache_req_lines(lines, "21601")
            print("boot3 cache requests:", creqs, flush=True)
            results.append(f"k3_cache_reqs={creqs}")

            def by_kind(kind):
                return [c for c in creqs if c[0] == "/cache/" + kind]

            def expect_count(kind, n, second_304=None):
                got = by_kind(kind)
                ok = len(got) == n
                if second_304 is not None and len(got) >= 2:
                    ok = ok and (got[1][1] == 304) == second_304
                print(f"cache {kind}: want {n} got {len(got)} "
                      f"statuses={[c[1] for c in got]} -> {ok}", flush=True)
                checks.append(ok)

            expect_count("maxage", 1)
            expect_count("etag", 2, second_304=True)
            expect_count("lastmod", 2, second_304=True)
            expect_count("vary", 2)
            expect_count("nostore", 2)
            expect_count("expires", 1)
            expect_count("private", 1)
            expect_count("public", 1)
            expect_count("nocache", 2, second_304=True)
            s3 = b3.serial_settled()
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: k4 lazy streams ----------------
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser())
            checks.append(b4.nav(f"{B}/k4.html"))
            rs = wait_beacon("k4", 480)
            print("K4 beacon:", rs, flush=True)
            results.append(f"k4={rs}")
            ok_burst = bool(rs) and rs[0].startswith("ok:kept:40")
            checks.append(ok_burst)
            if rs:
                m = re.search(r"text-ok", rs[0])
                checks.append(m is not None)
                m = re.search(r"stream:(\d+):first:(\d+):bad:(-?\d+)", rs[0])
                if m:
                    checks.append(int(m.group(1)) == 1048576)
                    checks.append(int(m.group(2)) == 0 and int(m.group(3)) == -1)
                else:
                    checks.append(False)
                    checks.append(False)
            else:
                checks.append(False)
                checks.append(False)
                checks.append(False)
            s4 = b4.serial_settled()
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")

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
