#!/usr/bin/env python3
"""o215: streaming body + Range + download resume + media seek + decode download.

Boots (one shared ext2-data.raw disk, DL.DB persists across boots):
  boot1  B1 stream read + B2 Range fetch/XHR (two navs, one boot).
  boot2  B3 download cancel -> resume (big.bin 3 MiB, ~11 KiB/s).
  boot3  B4 video seek + audio seek (two navs, one boot).
  boot4  B5 decode download + B6 no-Range fallback (two download navs).
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Server: o215-site :21501 (data) + :21502 (control).
Cancel uses the o200 pixel sweep over about:downloads Cancel links
(idx self-discovers via the [DL] cancel idx= line); the deterministic
about:downloads-cancel-<idx> URL is the fallback, with idx computed
from the [DL] rec lines printed at DL.DB load.
"""
import hashlib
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
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o215-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o215-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
CTL = "http://127.0.0.1:21502"
B = "http://10.0.2.2:21501"
VID_FRAME = re.compile(r"\[VID\] frame tag=([0-9a-fA-F]+) seq=([0-9a-fA-F]+) "
                       r"len=([0-9a-fA-F]+) sha=([0-9a-fA-F]+) ms=([0-9a-fA-F]+)")
CANCEL_X = 150
CANCEL_Y0, CANCEL_Y1, CANCEL_STEP = 160, 420, 12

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
    return re.findall(r"BEACON test=%s result=(\S+)" % re.escape(test), log)


def wait_beacon(test, timeout=120):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        rs = beacon_results(req_log(), test)
        if rs:
            return rs
        time.sleep(1)
    return []


def log_time(log, pat):
    """Server-log timestamp (@seconds) of the first line matching pat."""
    for line in log.splitlines():
        if re.search(pat, line):
            m = re.search(r"@(\d+\.\d+)\s*$", line)
            if m:
                return float(m.group(1))
    return None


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
             "-device", "nvme,serial=LONGOSO215,id=nv0",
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
        return False

    def nav_about(self, url, needle, budget=60):
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for(needle, budget, m)
            time.sleep(4)
            print(f"{self.name} nav_about {url}: {needle!r} -> {ok} attempt={attempt}", flush=True)
            if ok:
                return True
        return False

    def last_open_url(self):
        opens = re.findall(r"\[BROWSE\] open (\S+)", self.serial())
        return opens[-1] if opens else ""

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


def check_beacon(name, test, checks, results, timeout=120, expect="ok", prefix=False):
    rs = wait_beacon(test, timeout)
    print(f"{name} beacon {test}: {rs}", flush=True)
    results.append(f"{name.lower()}_{test}={rs}")
    if prefix:
        checks.append(bool(rs) and rs[0].startswith(expect))
    else:
        checks.append(rs == [expect])
    return rs


def debugfs(pf, req):
    r = subprocess.run(["debugfs", "-R", req, pf], capture_output=True, text=True)
    return r.stdout + r.stderr


def ext2_part(disk):
    """Extract the ext2 partition from a GPT disk image (partition starts
    at 1 MiB = sector 2048, verified o215 run1). Always re-extract: the
    shared disk changes between boots, and a cached extraction is a stale
    snapshot (o215 run3: B5 small.txt reported MISSING from a boot2-era
    snapshot although the file is on disk). /tmp is a 512 MB tmpfs and
    cannot hold a ~1 GiB partition, so the file lives in BASE and is
    cleaned with the run state."""
    out = os.path.join(BASE, "ext2-part.raw")
    if os.path.exists(out):
        os.remove(out)
    subprocess.run(["dd", f"if={disk}", f"of={out}", "bs=1M", "skip=1"],
                   check=True, capture_output=True)
    return out


def debugfs_sha(part, guest_path, host):
    """Dump a file from the ext2 partition via debugfs and return its sha256.
    Returns MISSING if the dump fails or yields an empty file (debugfs -R
    dump silently produces an empty file on error -- o215 run1)."""
    if os.path.exists(host):
        os.remove(host)
    r = subprocess.run(["debugfs", "-R", f"dump {guest_path} {host}", part],
                       capture_output=True, text=True)
    if r.returncode != 0 or r.stderr.strip():
        print(f"debugfs dump {guest_path}: rc={r.returncode} err={r.stderr.strip()[:200]}",
              flush=True)
    if not os.path.exists(host) or os.path.getsize(host) == 0:
        return "MISSING"
    return hashlib.sha256(open(host, "rb").read()).hexdigest()


def dl_progress(serial, name):
    """[(tag_hex, bytes)] from [DL] progress lines for one file."""
    out = []
    for m in re.finditer(r"\[DL\] progress tag=([0-9a-fA-F]+) name=" + re.escape(name) +
                         r" bytes=(\d+) total=", serial):
        out.append((m.group(1), int(m.group(2))))
    return out


def wait_progress(boot, name, min_bytes, timeout=300):
    """Wait until a [DL] progress line for `name` reaches min_bytes.
    Returns the bytes value, or None."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        for _tag, b in dl_progress(boot.serial(), name):
            if b >= min_bytes:
                return b
        time.sleep(1)
    return None


def _cancel_direct(boot, idx):
    """Direct-URL cancel (browser.c dl_cancel_action, prints [DL] cancel idx=).
    Returns the cancelled idx, or None."""
    m = len(boot.serial())
    ok = boot.nav_about("about:downloads-cancel-%d" % idx,
                        "[DL] cancel idx=", budget=60)
    if ok:
        mm = re.search(r"\[DL\] cancel idx=0*([0-9a-fA-F]+)", boot.serial()[m:])
        if mm:
            return int(mm.group(1), 16)
    return None


def cancel_download(boot, name, expect_idx=None, timeout=120):
    """Cancel an in-progress download. Direct-URL first (fast, deterministic;
    o215 run2: the o200 pixel sweep is too slow -- a 3 MiB download finishes
    before the sweep finds the link), pixel sweep only as fallback.
    Returns the cancelled idx, or None."""
    cancelled = None
    if expect_idx is not None:
        cancelled = _cancel_direct(boot, expect_idx)
        if cancelled is not None:
            print(f"cancel direct-URL idx={cancelled}", flush=True)
    if cancelled is None:
        for y in range(CANCEL_Y0, CANCEL_Y1 + 1, CANCEL_STEP):
            m = len(boot.serial())
            seat_click(boot.mon, CANCEL_X, y)
            time.sleep(0.75)
            s = boot.serial()[m:]
            mm = re.search(r"\[DL\] cancel idx=0*([0-9a-fA-F]+)", s)
            if mm:
                cancelled = int(mm.group(1), 16)
                print(f"cancel click y={y} idx={cancelled}", flush=True)
                break
            if boot.last_open_url() != "about:downloads":
                boot.nav_about("about:downloads", "[DL] show n=", budget=20)
            if not boot.alive():
                break
    if cancelled is None and expect_idx is not None:
        # sweep may have landed on a different record; retry direct once.
        cancelled = _cancel_direct(boot, expect_idx)
    print(f"cancelled {name} idx={cancelled} (expect {expect_idx})", flush=True)
    return cancelled


def dl_next_idx(serial):
    """Next DL.DB record index, from the [DL] rec lines at DL.DB load."""
    idxs = [int(m.group(1), 16)
            for m in re.finditer(r"\[DL\] rec idx=([0-9a-fA-F]+)", serial)]
    return (max(idxs) + 1) if idxs else 0


def vid_frames(text):
    out = []
    for m in VID_FRAME.finditer(text):
        out.append({"tag": int(m.group(1), 16), "seq": int(m.group(2), 16),
                    "len": int(m.group(3), 16), "sha": m.group(4).lower(),
                    "ms": int(m.group(5), 16)})
    return out


def main():
    checks = []
    results = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    for port in (21501, 21502):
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
                              "http://127.0.0.1:21501/b1.html"],
                             capture_output=True, text=True)
        print("preflight 21501 /b1.html:", "b1" in pre.stdout, flush=True)
        if "b1" not in pre.stdout:
            raise SystemExit("preflight 21501 failed")
        meta = ctl("/meta")
        print("preflight /meta lines:", len(meta.splitlines()), flush=True)
        meta_sha = {}
        for line in meta.splitlines():
            parts = line.split()
            if len(parts) == 3:
                meta_sha[parts[0]] = parts[2]
        print("meta files:", sorted(meta_sha), flush=True)

        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: B1 stream + B2 Range ----------------
        print("reset:", ctl("/reset"), flush=True)
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{B}/b1.html"))
            rs_first = wait_beacon("b1first", 60)
            print("B1 first-chunk beacon:", rs_first, flush=True)
            results.append(f"b1_first={rs_first}")
            checks.append(len(rs_first) == 1)
            rs_b1 = check_beacon("B1", "b1", checks, results, timeout=120, expect="ok", prefix=True)
            checks.append(b1.nav(f"{B}/b2.html"))
            check_beacon("B2", "b2", checks, results, timeout=120)
            s1 = b1.serial_settled()
            log = req_log()
            n_chunk = len(re.findall(r"CHUNK i=\d+", log))
            t_first = log_time(log, r"BEACON test=b1first")
            t_end = log_time(log, r"STREAM-END")
            print(f"B1 chunks={n_chunk} first_beacon@{t_first} stream_end@{t_end}", flush=True)
            results.append(f"b1_chunks={n_chunk} b1_first_t={t_first} b1_end_t={t_end}")
            checks.append(n_chunk == 16)
            # Streaming proof (o215 run2): the b1first beacon is a fetch and
            # queues behind /stream on the anet single-slot FIFO, so its
            # arrival time can never precede STREAM-END. Use the page's
            # guest-side first->last chunk duration instead (dur: in the b1
            # beacon; clock-offset-proof, only needs the guest clock to run
            # at real rate): incremental => ~15000 ms, buffered => ~0.
            dur = None
            if rs_b1:
                mm = re.search(r"dur:(\d+)", rs_b1[0])
                if mm:
                    dur = int(mm.group(1))
            print(f"B1 guest first->last duration: {dur} ms", flush=True)
            results.append(f"b1_dur={dur}")
            checks.append(dur is not None and dur >= 10000)
            n_r206 = len(re.findall(r"RANGE path=/range\.bin range=bytes=1024-2047 -> 206", log))
            n_r206b = len(re.findall(r"RANGE path=/range\.bin range=bytes=2048-3071 -> 206", log))
            print(f"B2 fetch-206 x{n_r206} xhr-206 x{n_r206b}", flush=True)
            results.append(f"b2_206={n_r206}/{n_r206b}")
            checks.append(n_r206 >= 1 and n_r206b >= 1)
            check_stk_halt("B1B2", s1, checks, results)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        # ---------------- boot2: B3 download cancel -> resume ----------------
        print("reset:", ctl("/reset"), flush=True)
        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            m = len(b2.serial())
            checks.append(b2.nav_fire(f"{B}/big.bin", "[DLP] submit tag=", budget=90))
            checks.append(b2.wait_for("[DOWNLOAD] started tag=00000000 name=big.bin", 90, m))
            prog = wait_progress(b2, "big.bin", 262144, timeout=300)
            print("B3 progress at cancel:", prog, flush=True)
            results.append(f"b3_progress={prog}")
            checks.append(prog is not None and prog >= 262144)
            # No intermediate about:downloads navigation: the direct-URL
            # cancel shows the page itself, and the extra navigation
            # costs the whole cancel window (run2 boot2: download
            # finished before the cancel URL was typed).
            cancelled = cancel_download(b2, "big.bin", expect_idx=0)
            checks.append(cancelled == 0)
            checks.append(b2.wait_for("[DOWNLOAD] cancelled name=big.bin", 60))
            # The cancelled line reports the exact on-disk partial size
            # (bounce bytes are dropped on cancel); the resume Range
            # offset must equal it exactly.
            s2c = b2.serial()
            mmc = re.search(r"\[DOWNLOAD\] cancelled name=big\.bin bytes=(\d+) partial kept", s2c)
            ondisk = int(mmc.group(1)) if mmc else None
            print("B3 on-disk partial:", ondisk, flush=True)
            results.append(f"b3_ondisk={ondisk}")
            checks.append(ondisk is not None and ondisk >= 262144)
            # resume: same URL again; the server must see a Range request.
            m = len(b2.serial())
            checks.append(b2.nav_fire(f"{B}/big.bin", "[DLP] submit tag=", budget=90))
            checks.append(b2.wait_for("[DOWNLOAD] finished name=big.bin", 600, m))
            log = req_log()
            mm = re.search(r"RANGE path=/big\.bin range=bytes=(\d+)- -> 206 (\d+)-", log)
            print("B3 resume Range:", mm.group(0) if mm else None, flush=True)
            results.append(f"b3_resume={mm.group(0) if mm else None} b3_ondisk={ondisk}")
            checks.append(mm is not None)
            if mm:
                off = int(mm.group(1))
                checks.append(ondisk is not None and off == ondisk)
            s2 = b2.serial_settled()
            check_stk_halt("B3", s2, checks, results)
        finally:
            b2.stop()
            snapshot_requests("boot2")
        # B3 file check (disk is idle now): sha of the resumed file.
        # ext2-data.raw is a GPT disk; debugfs needs the ext2 partition
        # (starts at 1 MiB = sector 2048). Extract once, reuse below.
        part = ext2_part(disk)
        host = os.path.join(BASE, "big.bin")
        sha = debugfs_sha(part, "/DOWNLOADS/big.bin", host)
        print(f"B3 debugfs sha={sha} expect={meta_sha.get('big.bin')}", flush=True)
        results.append(f"b3_sha={sha}")
        checks.append(sha == meta_sha.get("big.bin"))

        # ---------------- boot3: B4 video seek + audio seek ----------------
        print("reset:", ctl("/reset"), flush=True)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{B}/b4.html"))
            rs = wait_beacon("b4v", 120)
            print("B4 video beacon:", rs, flush=True)
            results.append(f"b4v={rs}")
            ct = None
            if rs:
                mm = re.search(r"ct:([0-9.]+)", rs[0])
                if mm:
                    ct = float(mm.group(1))
            checks.append(bool(rs) and rs[0].startswith("ok:ct:"))
            checks.append(ct is not None and 4.5 <= ct <= 8.0)
            # o215 run8: the beacon arrives ~3 s after the seek but the
            # post-seek frames decode at ~1/s for ~7 s more; reading the
            # serial at once races the decode/flush (run7 saw 0 frames
            # though the serial later shows seq 3-9). Wait for the video
            # to finish before counting frames after the seek.
            time.sleep(6)
            s3a = b3.serial()
            n_seek = len(re.findall(r"\[VID\] seek el=", s3a))
            i_seek = s3a.find("[VID] seek el=")
            n_frames_after = len(VID_FRAME.findall(s3a[i_seek:])) if i_seek >= 0 else 0
            print(f"B4 vid seek lines={n_seek} frames after seek={n_frames_after}", flush=True)
            results.append(f"b4_seek={n_seek} b4_frames_after={n_frames_after}")
            checks.append(n_seek >= 1 and n_frames_after >= 1)
            log = req_log()
            mrange = re.search(r"GET /stream\.mjpeg\?frames=10&pace=1000 range=(bytes=\d+-)", log)
            print("B4 mjpeg Range:", mrange.group(1) if mrange else None, flush=True)
            results.append(f"b4_mjpeg_range={mrange.group(1) if mrange else None}")
            checks.append(mrange is not None)
            checks.append(b3.nav(f"{B}/b5.html"))
            rs = wait_beacon("b4a", 120)
            print("B4 audio beacon:", rs, flush=True)
            results.append(f"b4a={rs}")
            ct = None
            if rs:
                mm = re.search(r"ct:([0-9.]+)", rs[0])
                if mm:
                    ct = float(mm.group(1))
            checks.append(bool(rs) and rs[0].startswith("ok:ct:"))
            checks.append(ct is not None and 4.9 <= ct <= 5.1)
            s3 = b3.serial_settled()
            n_aud = len(re.findall(r"\[AUD\] seek idx=", s3))
            print(f"B4 aud seek lines={n_aud}", flush=True)
            results.append(f"b4_aud_seek={n_aud}")
            checks.append(n_aud >= 1)
            check_stk_halt("B4", s3, checks, results)
        finally:
            b3.stop()
            snapshot_requests("boot3")

        # ---------------- boot4: B5 decode download + B6 no-Range fallback ----------------
        print("reset:", ctl("/reset"), flush=True)
        b4 = Boot("boot4", disk)
        try:
            checks.append(b4.open_browser())
            # B5: small.txt.gz -> decoded small.txt on disk.
            m = len(b4.serial())
            checks.append(b4.nav_fire(f"{B}/small.txt.gz", "[DLP] submit tag=", budget=90))
            checks.append(b4.wait_for("[DOWNLOAD] finished name=small.txt", 180, m))
            # B6: norange.bin 1 MiB; cancel ~256 KiB in, re-download.
            # idx_base from the LIVE table: dl_next_idx() reads [DL] rec
            # lines from DL.DB load, which miss records created after the
            # load (B5 small.txt takes slot 2, so norange.bin is slot 3).
            # [DL] show n= is the current record count; slots are
            # contiguous from 0 here, so the next slot == count. This
            # navigation runs BEFORE the norange.bin submit, so it does
            # not eat into the cancel window.
            b4.nav_about("about:downloads", "[DL] show n=", budget=60)
            mm_n = re.search(r"\[DL\] show n=0*([0-9a-fA-F]+)", b4.serial())
            idx_base = int(mm_n.group(1), 16) if mm_n else dl_next_idx(b4.serial())
            print("B6 dl idx base:", idx_base, flush=True)
            results.append(f"b6_idx_base={idx_base}")
            m = len(b4.serial())
            checks.append(b4.nav_fire(f"{B}/norange.bin", "[DLP] submit tag=", budget=90))
            prog = wait_progress(b4, "norange.bin", 262144, timeout=300)
            print("B6 progress at cancel:", prog, flush=True)
            results.append(f"b6_progress={prog}")
            checks.append(prog is not None and prog >= 262144)
            # (see B3: no intermediate about:downloads navigation here)
            # dl_next_idx() returns max+1, i.e. the index the new download
            # takes itself (o215 run1 off-by-one: idx_base+1 does not exist).
            cancelled = cancel_download(b4, "norange.bin", expect_idx=idx_base)
            checks.append(cancelled == idx_base)
            checks.append(b4.wait_for("[DOWNLOAD] cancelled name=norange.bin", 60))
            n_prog_before = len(dl_progress(b4.serial(), "norange.bin"))
            m = len(b4.serial())
            checks.append(b4.nav_fire(f"{B}/norange.bin", "[DLP] submit tag=", budget=90))
            checks.append(b4.wait_for("[DOWNLOAD] finished name=norange.bin", 400, m))
            log = req_log()
            # the second norange request must have carried a Range and got 200.
            reqs = re.findall(r"RANGE path=/norange\.bin range=(bytes=\d+-) -> 200 \(ignored\)", log)
            print("B6 norange 200-after-Range hits:", len(reqs), reqs, flush=True)
            results.append(f"b6_norange200={reqs}")
            checks.append(len(reqs) >= 1)
            # restart-from-0 proof: first progress line after the cancel
            # is the fresh download's first 256 KiB step (262144..524287);
            # a resumed (206) download would start at resume_from+262144.
            post = dl_progress(b4.serial(), "norange.bin")[n_prog_before:]
            print("B6 post-cancel progress:", post[:4], flush=True)
            results.append(f"b6_post_prog={post[:4]}")
            checks.append(len(post) >= 1 and 262144 <= post[0][1] < 524288)
            s4 = b4.serial_settled()
            check_stk_halt("B5B6", s4, checks, results)
        finally:
            b4.stop()
            snapshot_requests("boot4")
        # B5/B6 file checks (disk idle now).
        part = ext2_part(disk)
        for name, guest_path in (("small.txt", "/DOWNLOADS/small.txt"),
                                 ("norange.bin", "/DOWNLOADS/norange.bin")):
            host = os.path.join(BASE, name)
            sha = debugfs_sha(part, guest_path, host)
            print(f"{name} debugfs sha={sha} expect={meta_sha.get(name)}", flush=True)
            results.append(f"{name}_sha={sha}")
            checks.append(sha == meta_sha.get(name))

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
