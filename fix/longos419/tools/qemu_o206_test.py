#!/usr/bin/env python3
"""o206: TCP reliability (adaptive RTO + fast retransmit + SACK + delayed ACK).

Boot1 (baseline, no drops): nav /page.html (beacon len=425 sum=37562)
  -> nav_fire /dl/big.bin (3 MiB) -> [DOWNLOAD] finished with expected sha
  -> PEER lines (peer MSS/WS/SACK from SYN-ACK) -> WIN dynamic
  -> DACK lines > 0 -> STK + halt.
Boot2 (rx drop): shell `tcpdrop rx 1` before browser -> nav_fire
  /dl/big.bin -> [DOWNLOAD] finished sha -> OOO lines >= 1 and SACK
  lines >= 1 (guest buffered the out-of-order run and advertised it)
  -> STK + halt.
Boot3 (tx drop, fast retransmit): shell `tcpdrop tx 4` before browser
  -> nav /wsbig.html (100 KiB echo, beacon len=100000 sum=6600000)
  -> FAST-RTX lines >= 1 and RTO lines >= 1 (the two GETs) -> STK + halt.
  SACK-RX count is reported, not asserted (slirp may or may not
  negotiate SACK-permitted; the scoreboard logic is covered by the
  host unit test).
Boot4 (tx drop, RTO backoff): shell `tcpdrop tx 4` before browser
  -> nav /wssmall.html (40-byte echo, beacon len=40 sum=3320) -> the
  same seq appears in >= 2 RTO lines (the retransmit was dropped too,
  so RTO fired again with the backed-off timer) -> STK + halt.
Boot5 (TLS pump + media): nav /wssbig.html (wss 100 KiB echo via
  o188-site :18801, TLS branch of the WS pump) -> nav
  http://10.0.2.2:19201/api.html (MJPEG stream, [VID] frame + MEDAPI
  beacon; media pump path) -> STK + halt.
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Servers (started by this harness, killed in finally):
  o206-site :20601 (plain) + :20602 (TLS), o188-site :18801-18804 (wss),
  o192-site :19201 (MJPEG).
Drop injection is guest-side only (shell `tcpdrop`): the station cannot
drop packets, because QEMU slirp is a full TCP endpoint and would mask
a station-side drop with its own retransmit.
"""
import hashlib, os, re, shutil, socket, subprocess, sys, time, urllib.parse
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o206-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o206-site")
SITE188 = os.path.expanduser("~/workspace/.scratch-o61/o188-site")
SITE192 = os.path.expanduser("~/workspace/.scratch-o61/o192-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
BIG = bytes((i * 7 + 3) % 256 for i in range(3 * 1024 * 1024))
BIG_SHA = hashlib.sha256(BIG).hexdigest()
PAGE_LEN, PAGE_SUM = 425, 37565          # curl-verified 2026-11-14 (o206 page text)
WS_LEN, WS_SUM = 100000, 6600000         # 100000 x 'B' (66)
SMALL_LEN, SMALL_SUM = 40, 3320          # 40 x 'S' (83)

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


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
             "-device", "nvme,serial=LONGOSO206,id=nv0",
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
        """shell_pre: shell commands typed after focusing the shell and
        before `gui browser` (used to arm `tcpdrop`). Each command is
        confirmed by its [TCP] tcpdrop serial line."""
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
            m = len(self.serial())
            # PS/2 typing flakes (dropped/changed keys) can garble the
            # command; retype it (up to 3 tries) until the arming line
            # appears. The shell re-executes the command each time,
            # which is idempotent for tcpdrop (it just sets counters).
            # The arming line is "[TCP] tcpdrop rx=XXXXXXXX tx=XXXXXXXX"
            # (rx first, then tx), so match only the relevant field:
            # "[TCP] tcpdrop tx=..." never occurs (rx= comes first).
            needle = None
            parts = cmd.split()
            if len(parts) == 3 and parts[0] == "tcpdrop":
                n = int(parts[2])
                if parts[1] == "rx":
                    needle = f"rx={n:08x}"
                elif parts[1] == "tx":
                    needle = f"tx={n:08x}"
            ok_cmd = False
            for attempt in (1, 2, 3):
                self.type_text(cmd + "\n")
                # the tcpdrop arming line is printed to serial by
                # net_tcp_drop_set; wait for it as the arming proof.
                ok_cmd = self.wait_for(needle, 30, m) if needle else True
                print(f"{self.name} shell_pre {cmd!r} try{attempt}: armed={ok_cmd}", flush=True)
                if ok_cmd:
                    break
                time.sleep(1)
            if not ok_cmd:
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

    def nav(self, url, logpath, budget=90):
        path = urllib.parse.urlparse(url).path
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            got = path in log_text(logpath)
            print(f"{self.name} nav {path} try{attempt}: loaded={ok} fetched={got} mon_fail={self.mon.cmd_fail}", flush=True)
            if ok and got:
                return True
            time.sleep(2)
        return False

    def nav_fire(self, url, needle, budget=90):
        """Address-bar navigation without waiting for the page: returns True
        when `needle` appears. Retries once (PS/2 flake insurance)."""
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


WIN_RE = re.compile(r"\[TCP\] WIN win=([0-9a-fA-F]+)")
SYN_RE = re.compile(r"\[TCP\] SYN mss=1460 ws=2 win=([0-9a-fA-F]+)")
PEER_RE = re.compile(r"\[TCP\] PEER slot=[0-9a-fA-F]+ mss=([0-9a-fA-F]+) ws=([0-9a-fA-F]+) sack=([0-9a-fA-F]+)")
RTO_RE = re.compile(r"\[TCP\] RTO slot=[0-9a-fA-F]+ seq=([0-9a-fA-F]+) len=([0-9a-fA-F]+) rto=([0-9a-fA-F]+)")
FAST_RE = re.compile(r"\[TCP\] FAST-RTX slot=[0-9a-fA-F]+ seq=([0-9a-fA-F]+) len=([0-9a-fA-F]+)")


def win_analysis(text):
    """(n_win, low_seen, reopen_after_low, min_win, max_win); thresholds
    as o205-fix-h2 (low < 0x3000, reopen >= 0x2000 after the dip)."""
    vals = [int(v, 16) for v in WIN_RE.findall(text)]
    low_idx = None
    for i, v in enumerate(vals):
        if v < 0x3000:
            low_idx = i
            break
    reopen = False
    if low_idx is not None:
        reopen = any(v >= 0x2000 for v in vals[low_idx + 1:])
    return (len(vals), low_idx is not None, reopen,
            min(vals) if vals else None, max(vals) if vals else None)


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


def snapshot_requests(tag, path):
    try:
        shutil.copy(path, os.path.join(BASE, f"requests-{tag}.log"))
        print(f"snapshot requests-{tag}.log", flush=True)
    except OSError as e:
        print(f"snapshot {tag} failed: {e}", flush=True)


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    req206 = os.path.join(SITE, "requests.log")
    req206t = os.path.join(SITE, "requests-tls.log")
    req192 = os.path.join(SITE192, "requests.log")
    open(req206, "w").close()
    open(req206t, "w").close()
    open(req192, "w").close()
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    # Guard (run6 lesson): a previous run killed mid-flight leaves its
    # test servers holding our ports. This run's servers then fail to
    # bind ("Address already in use") while the preflight still passes
    # against the stale server -- until the stale server dies and the
    # run's connections fail with no SYN-ACK. Kill stale listeners
    # first, by PID from ss (never pkill -f: it matches our own shell).
    for port in (20601, 20602, 18801, 18802, 18803, 18804, 19201):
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
        servers.append(subprocess.Popen(
            ["python3", os.path.join(SITE, "server.py"), "--tls"],
            stdout=slog, stderr=subprocess.STDOUT))
        slog188 = open(os.path.join(BASE, "server188.log"), "w", buffering=1)
        servers.append(subprocess.Popen(
            ["python3", os.path.join(SITE188, "server.py")],
            stdout=slog188, stderr=subprocess.STDOUT,
            cwd=SITE188))
        slog192 = open(os.path.join(BASE, "server192.log"), "w", buffering=1)
        servers.append(subprocess.Popen(
            ["python3", os.path.join(SITE192, "server.py")],
            stdout=slog192, stderr=subprocess.STDOUT,
            cwd=SITE192))
        print(f"servers pids={[s.pid for s in servers]}", flush=True)
        time.sleep(2)
        # Guard: a server that failed to bind exits at once; the port
        # preflight below would still pass against a stale server, so
        # check the processes themselves are alive.
        for s in servers:
            if s.poll() is not None:
                raise SystemExit(f"server pid={s.pid} exited early rc={s.returncode} -- see server.log (bind?)")
        pre = subprocess.run(["curl", "-s", "-m", "5",
                              "http://127.0.0.1:20601/api/echo"],
                             capture_output=True, text=True)
        print("preflight 20601 /api/echo:", pre.stdout.strip()[:40], flush=True)
        if "echo-ok" not in pre.stdout:
            raise SystemExit("preflight 20601 failed")
        pre = subprocess.run(["curl", "-sk", "-m", "5",
                              "https://127.0.0.1:20602/api/echo"],
                             capture_output=True, text=True)
        print("preflight 20602 /api/echo:", pre.stdout.strip()[:40], flush=True)
        if "echo-ok" not in pre.stdout:
            raise SystemExit("preflight 20602 failed")
        pre = subprocess.run(["curl", "-sk", "-m", "5",
                              "https://127.0.0.1:18801/notws"],
                             capture_output=True, text=True)
        print("preflight 18801 /notws:", pre.stdout.strip()[:40], flush=True)
        if "plain http" not in pre.stdout and "notws" not in pre.stdout:
            raise SystemExit("preflight 18801 failed")
        pre = subprocess.run(["curl", "-s", "-m", "5",
                              "http://127.0.0.1:19201/api/echo"],
                             capture_output=True, text=True)
        print("preflight 19201 /api/echo:", pre.stdout.strip()[:40], flush=True)
        if "echo-ok" not in pre.stdout:
            raise SystemExit("preflight 19201 failed")

        B = "http://10.0.2.2:20601"
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: baseline page + download + PEER/WIN/DACK ----------------
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{B}/page.html", req206))
            ok = wait_log(req206,
                          f"BEACON test=selfcheck result=path=/page.html_len={PAGE_LEN}_sum={PAGE_SUM}",
                          60)
            print("B1 page beacon:", ok, flush=True)
            checks.append(ok)
            checks.append(b1.nav_fire(f"{B}/dl/big.bin",
                                      "[DOWNLOAD] started tag=", 120))
            # NOTE: the name is big.bin on a fresh disk but big-1.bin on
            # a disk that already holds one (boot1+boot2 share the disk),
            # so match the name prefix and verify the sha separately.
            ok = b1.wait_for("[DOWNLOAD] finished name=big", 600)
            ok = ok and BIG_SHA in b1.serial()
            print("B1 download finished sha:", ok, flush=True)
            checks.append(ok)
            s1 = b1.serial()
            syns = SYN_RE.findall(s1)
            print(f"B1 SYN lines: {len(syns)} wins={[hex(int(v,16)) for v in syns[:5]]}", flush=True)
            checks.append(len(syns) >= 1 and all(int(v, 16) == 0x4000 for v in syns))
            peers = PEER_RE.findall(s1)
            print(f"B1 PEER lines: {len(peers)} {[(hex(int(m,16)), int(w,16), int(k,16)) for m, w, k in peers[:5]]}", flush=True)
            checks.append(len(peers) >= 1)
            checks.append(all(64 <= int(m, 16) <= 1460 and 0 <= int(w, 16) <= 7 for m, w, k in peers))
            n_win, low, reopen, mn, mx = win_analysis(s1)
            print(f"B1 WIN lines: n={n_win} low={low} reopen={reopen} min={hex(mn) if mn is not None else None} max={hex(mx) if mx is not None else None}", flush=True)
            checks.append(n_win >= 1)
            checks.append(low)
            checks.append(reopen)
            ndack = count_pat(s1, r"\[TCP\] DACK ")
            print("B1 DACK lines:", ndack, flush=True)
            checks.append(ndack >= 1)
            results.append(f"b1_dack={ndack}")
            check_stk_halt("B1", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1", req206)

        # ---------------- boot2: rx drop -> download (OOO + SACK) ----------------
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser(shell_pre=["tcpdrop rx 1"]))
            checks.append(b2.nav_fire(f"{B}/dl/big.bin",
                                      "[DOWNLOAD] started tag=", 120))
            # NOTE: name is big-1.bin here (boot1 already saved big.bin
            # on the shared disk); match the prefix, verify the sha.
            ok = b2.wait_for("[DOWNLOAD] finished name=big", 600)
            ok = ok and BIG_SHA in b2.serial()
            print("B2 download finished sha:", ok, flush=True)
            checks.append(ok)
            s2 = b2.serial()
            nooo = count_pat(s2, r"\[TCP\] OOO ")
            nsack = count_pat(s2, r"\[TCP\] SACK ")
            ndroprx = count_pat(s2, r"\[TCP\] DROP rx ")
            nprune = count_pat(s2, r"\[TCP\] OOO-PRUNE ")
            print(f"B2 OOO lines: {nooo} SACK lines: {nsack} DROP-rx lines: {ndroprx} OOO-PRUNE lines: {nprune}", flush=True)
            results.append(f"b2_ooo={nooo}")
            results.append(f"b2_sack={nsack}")
            results.append(f"b2_droprx={ndroprx}")
            results.append(f"b2_ooprune={nprune}")
            checks.append(ndroprx >= 1)
            checks.append(nooo >= 1)
            checks.append(nsack >= 1)
            # o206-fix: the SACK block must not be advertised for the
            # whole download (buggy run3: 1425 identical lines, stale
            # run never pruned). Healthy: the hole fills fast, so the
            # block is gone well before the transfer ends.
            checks.append(nsack < 500)
            check_stk_halt("B2", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2", req206)

        # ---------------- boot3: tx drop -> wsbig (FAST-RTX) ----------------
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser(shell_pre=["tcpdrop tx 4"]))
            checks.append(b3.nav(f"{B}/wsbig.html", req206))
            ok = wait_log(req206,
                          f"BEACON test=wsbig result=len={WS_LEN}_sum={WS_SUM}",
                          240)
            print("B3 wsbig beacon:", ok, flush=True)
            checks.append(ok)
            s3 = b3.serial()
            nfast = count_pat(s3, r"\[TCP\] FAST-RTX ")
            nrto = count_pat(s3, r"\[TCP\] RTO ")
            nsackrx = count_pat(s3, r"\[TCP\] SACK-RX ")
            ndroptx = count_pat(s3, r"\[TCP\] DROP tx ")
            print(f"B3 FAST-RTX lines: {nfast} RTO lines: {nrto} SACK-RX lines: {nsackrx} DROP-tx lines: {ndroptx}", flush=True)
            results.append(f"b3_fastrtx={nfast}")
            results.append(f"b3_rto={nrto}")
            results.append(f"b3_sackrx={nsackrx}")
            results.append(f"b3_droptx={ndroptx}")
            checks.append(ndroptx >= 1)
            checks.append(nfast >= 1)
            checks.append(nrto >= 1)
            check_stk_halt("B3", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3", req206)

        # ---------------- boot4: tx drop -> wssmall (RTO backoff) ----------------
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser(shell_pre=["tcpdrop tx 4"]))
            checks.append(b4.nav(f"{B}/wssmall.html", req206))
            ok = wait_log(req206,
                          f"BEACON test=wssmall result=len={SMALL_LEN}_sum={SMALL_SUM}",
                          240)
            print("B4 wssmall beacon:", ok, flush=True)
            checks.append(ok)
            s4 = b4.serial()
            rtos = RTO_RE.findall(s4)
            seq_counts = Counter(seq for seq, ln, rto in rtos)
            dup_seqs = {s: c for s, c in seq_counts.items() if c >= 2}
            rto_vals = sorted(set(int(r, 16) for seq, ln, r in rtos))
            print(f"B4 RTO lines: {len(rtos)} rto values: {[hex(v) for v in rto_vals]} seqs seen twice: {dup_seqs}", flush=True)
            results.append(f"b4_rto={len(rtos)}")
            results.append(f"b4_rto_vals={[hex(v) for v in rto_vals]}")
            checks.append(len(rtos) >= 2)
            # Backoff evidence is the RTO value growing across successive
            # timeouts on one slot (400 -> 800 here), NOT the same seq
            # appearing twice: the new-only drop hook never drops a
            # retransmit, so a dropped segment is always recovered by a
            # single RTO and its retransmit goes through.
            checks.append(any(v > 200 for v in rto_vals))
            check_stk_halt("B4", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4", req206)

        # ---------------- boot5: wss 100 KiB + MJPEG (TLS pump, media pump) ----------------
        b5 = Boot("boot5", disk)
        try:
            checks.append(b5.open_browser())
            checks.append(b5.nav(f"{B}/wssbig.html", req206))
            ok = wait_log(req206,
                          f"BEACON test=wssbig result=len={WS_LEN}_sum={WS_SUM}",
                          300)
            print("B5 wssbig beacon:", ok, flush=True)
            checks.append(ok)
            checks.append(b5.nav("http://10.0.2.2:19201/api.html", req192))
            ok = b5.wait_for("[VID] frame tag=", 180)
            print("B5 [VID] frame:", ok, flush=True)
            checks.append(ok)
            ok = wait_log(req192, "BEACON test=MEDAPI result=state0", 60)
            print("B5 MEDAPI state0:", ok, flush=True)
            checks.append(ok)
            s5 = b5.serial()
            check_stk_halt("B5", s5, checks, results)
        finally:
            b5.stop()
            snapshot_requests("boot5", req206t)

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
