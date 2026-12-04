#!/usr/bin/env python3
"""o214: fetch/XHR modernisation.

Boots (one shared ext2-data.raw disk, station reset before each boot):
  boot1  B1 fetch headers/arrayBuffer/Response.headers + B7 307/308
         (two navs, one boot): pages /b1.html /b7.html, beacons b1/b7.
  boot2  B2 CORS allow: /b2.html fetches cross-origin POST to :21411
         /cors?allow=1; station must show OPTIONS before POST.
  boot3  B3 CORS deny: /b3.html fetches :21411 /cors?allow=0; preflight
         403, main POST zero times, fetch rejects with TypeError.
  boot4  B4 abort: /b4.html fetch /slow?ms=8000 with
         AbortSignal.timeout(500) -> TimeoutError, then /echo still works.
  boot5  B5 EventSource: /b5.html collects 3 SSE events (one/update/two/
         three) and beacons the joined data.
  boot6  B6 https: page https://10.0.2.2:21403/b6.html; fetch + XHR over
         https, cookie set + read over https.
  boot7  B8 XHR: /b8.html responseType arraybuffer byte check + XHR
         timeout=500 on /slow fires ontimeout.
  boot8  B9 credentials: same-origin default/omit + cross-origin
         include/omit against :21411.
  boot9  B10 same-origin mode reject (zero requests) + no-cors opaque
         (status 0, exactly one GET /echo on :21411).
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o214-site :21401 (plain) + :21411 (cross origin) + :21402
  (control) + :21403 (TLS 1.3, P-384 chain, no staple).
"""
import os, re, shutil, socket, subprocess, sys, threading, time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o214-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o214-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21402"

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


def beacon_results(log, test):
    """All BEACON result values for one test, in order."""
    return re.findall(r"BEACON test=%s result=(\S+)" % re.escape(test), log)


def wait_beacon(test, timeout=120):
    """Poll the station log until a BEACON for `test` appears."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        rs = beacon_results(req_log(), test)
        if rs:
            return rs
        time.sleep(1)
    return []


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
             "-device", "nvme,serial=LONGOSO214,id=nv0",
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


def check_beacon(name, test, checks, results, timeout=120, expect="ok"):
    rs = wait_beacon(test, timeout)
    print(f"{name} beacon {test}: {rs}", flush=True)
    results.append(f"{name.lower()}_{test}={rs}")
    checks.append(rs == [expect])
    return rs


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    for port in (21401, 21402, 21403, 21411):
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
                              "http://127.0.0.1:21401/b1.html"],
                             capture_output=True, text=True)
        print("preflight 21401 /b1.html:", "b1" in pre.stdout, flush=True)
        if "b1" not in pre.stdout:
            raise SystemExit("preflight 21401 failed")
        pre6 = subprocess.run(["curl", "-sk", "-m", "5",
                               "https://127.0.0.1:21403/b6.html"],
                              capture_output=True, text=True)
        print("preflight 21403 /b6.html:", "b6" in pre6.stdout, flush=True)
        if "b6" not in pre6.stdout:
            raise SystemExit("preflight 21403 failed")
        print("preflight control /count:", ctl("/count"), flush=True)

        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: B1 + B7 ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav("http://10.0.2.2:21401/b1.html"))
            check_beacon("B1", "b1", checks, results)
            checks.append(b1.nav("http://10.0.2.2:21401/b7.html"))
            check_beacon("B7", "b7", checks, results)
            s1 = b1.serial_settled()
            log = req_log()
            n_hdr = len(re.findall(r"X-TEST-214 hello214", log))
            print(f"B1 X-Test-214 echoed x{n_hdr}", flush=True)
            results.append(f"b1_hdr_echo={n_hdr}")
            checks.append(n_hdr >= 1)
            check_stk_halt("B1B7", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: B2 CORS allow ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav("http://10.0.2.2:21401/b2.html"))
            check_beacon("B2", "b2", checks, results)
            log = req_log()
            i_opt = log.find("OPTIONS /cors?allow=1")
            i_post = log.find("POST /cors?allow=1")
            print(f"B2 OPTIONS@{i_opt} POST@{i_post}", flush=True)
            results.append(f"b2_opt={i_opt} b2_post={i_post}")
            checks.append(i_opt >= 0 and i_post > i_opt)
            s2 = b2.serial_settled()
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")

        # ---------------- boot3: B3 CORS deny ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav("http://10.0.2.2:21401/b3.html"))
            check_beacon("B3", "b3", checks, results, expect="denied-ok")
            log = req_log()
            n_opt = len(re.findall(r"OPTIONS /cors\?allow=0", log))
            n_post = len(re.findall(r"POST /cors\?allow=0", log))
            print(f"B3 OPTIONS x{n_opt} POST x{n_post}", flush=True)
            results.append(f"b3_opt={n_opt} b3_post={n_post}")
            checks.append(n_opt >= 1)
            checks.append(n_post == 0)
            s3 = b3.serial_settled()
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: B4 abort ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser())
            checks.append(b4.nav("http://10.0.2.2:21401/b4.html"))
            check_beacon("B4", "b4", checks, results, timeout=150)
            s4 = b4.serial_settled()
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")

        # ---------------- boot5: B5 EventSource ----------------
        print("reset:", ctl("/reset"), flush=True)
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser())
            checks.append(b5.nav("http://10.0.2.2:21401/b5.html"))
            check_beacon("B5", "b5", checks, results, timeout=150)
            log = req_log()
            n_sse = len(re.findall(r"SSE-START", log))
            print(f"B5 SSE-START x{n_sse}", flush=True)
            results.append(f"b5_sse={n_sse}")
            checks.append(n_sse >= 1)
            s5 = b5.serial_settled()
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5")

        # ---------------- boot6: B6 https ----------------
        print("reset:", ctl("/reset"), flush=True)
        b6 = Boot("boot6", disk)
        try:
            checks.append(b6.open_browser())
            checks.append(b6.nav("https://10.0.2.2:21403/b6.html"))
            check_beacon("B6", "b6", checks, results, timeout=150)
            log = req_log()
            n_tls = len(re.findall(r"TLS conn=\d+ port=21403", log))
            print(f"B6 TLS conns x{n_tls}", flush=True)
            results.append(f"b6_tls={n_tls}")
            checks.append(n_tls >= 1)
            s6 = b6.serial_settled()
            check_stk_halt("B6", s6, checks, results)
        finally:
            b6.stop()
            snapshot_requests("boot6")

        # ---------------- boot7: B8 XHR ----------------
        print("reset:", ctl("/reset"), flush=True)
        b7 = Boot("boot7", disk)
        try:
            checks.append(b7.open_browser())
            checks.append(b7.nav("http://10.0.2.2:21401/b8.html"))
            check_beacon("B8", "b8", checks, results, timeout=150)
            s7 = b7.serial_settled()
            check_stk_halt("B8", s7, checks, results)
        finally:
            b7.stop()
            snapshot_requests("boot7")

        # ---------------- boot8: B9 credentials ----------------
        print("reset:", ctl("/reset"), flush=True)
        b8 = Boot("boot8", disk)
        try:
            checks.append(b8.open_browser())
            checks.append(b8.nav("http://10.0.2.2:21401/b9.html"))
            check_beacon("B9", "b9", checks, results, timeout=150)
            s8 = b8.serial_settled()
            check_stk_halt("B9", s8, checks, results)
        finally:
            b8.stop()
            snapshot_requests("boot8")

        # ---------------- boot9: B10 same-origin + no-cors ----------------
        print("reset:", ctl("/reset"), flush=True)
        b9 = Boot("boot9", disk)
        try:
            checks.append(b9.open_browser())
            checks.append(b9.nav("http://10.0.2.2:21401/b10.html"))
            check_beacon("B10", "b10", checks, results, timeout=150)
            log = req_log()
            n_echo = len(re.findall(r"port=21411 GET /echo", log))
            print(f"B10 port=21411 GET /echo x{n_echo}", flush=True)
            results.append(f"b10_echo21411={n_echo}")
            checks.append(n_echo == 1)
            s9 = b9.serial_settled()
            check_stk_halt("B10", s9, checks, results)
        finally:
            b9.stop()
            snapshot_requests("boot9")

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
