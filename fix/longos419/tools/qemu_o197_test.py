#!/usr/bin/env python3
"""o197: history persistence + about:history page.
Boot1 (fresh disk): navigate 12 pages -> back chain 11 steps -> forward
  chain 11 steps -> about:history shows 12 -> host-side HIST.DB parse
  (12 records, URLs/titles/ts) -> halt scan.
Boot2 (same disk): about:history still 12 (restart persistence) ->
  click newest entry opens p12 -> click "Clear history" -> 0 entries
  (host-side HIST.DB has 0 records) -> halt scan.
Boot3 (corrupted HIST.DB): load falls back to empty, history page 0.
RESULT is written to <state>/RESULT.txt as well as printed (o188
lesson: the tee'd harness log was never saved).
Click coordinates (calibrated by tools/qemu_o197_probe.py on the
deterministic history-page layout; window at (110,46), content top
absolute y=104):
  CLICK_NEWEST / CLICK_CLEAR: filled in after the probe run.
"""
import os, re, shutil, socket, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o197-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o197-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]

CLICK_NEWEST = (150, 214)   # o203: +24px for the o199 tab bar (ctop 34->58); newest entry line 4 (probe2: li=4 best=a via=box, p12 opened); link text spans x 122..290 (whole line is the link since fix2)
CLICK_CLEAR = (150, 184)    # o203: +24px for the o199 tab bar; "Clear history": line 2 center (o203r2 serial: y=190 hit li=2 Clear, y=160 hit li=1 h1); link text spans x 122..226
BACK_BTN = (127, 84)
FWD_BTN = (161, 84)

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
             "-device", "nvme,serial=LONGOSO197,id=nv0",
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
                return fh.read().decode("utf-8", errors="replace")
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

    def open_browser(self):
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
        path = url.split("19701", 1)[1]
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            got = path in requests_log()
            print(f"{self.name} nav {path} try{attempt}: loaded={ok} fetched={got} mon_fail={self.mon.cmd_fail}", flush=True)
            if ok and got:
                return True
            time.sleep(2)
        return False

    def nav_hist(self, expect_n, budget=60):
        """Open about:history via the address bar; return True iff the
        serial shows [HIST] show n=<expect_n> (hex)."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text("about:history\n")
            ok = self.wait_for("[HIST] show n=", budget, m)
            time.sleep(2)
            n = hist_show_n(self.serial()[m:])
            print(f"{self.name} hist try{attempt}: shown={ok} n={n} want={expect_n}", flush=True)
            if ok and n == expect_n:
                return True
            time.sleep(2)
        return False

    def click_open(self, url, x, y, budget=60):
        """Click at (x,y); True iff [BROWSE] open <url> follows."""
        m = len(self.serial())
        seat_click(self.mon, x, y)
        ok = self.wait_for(f"[BROWSE] open {url}", budget, m)
        time.sleep(2)
        print(f"{self.name} click_open {url} at ({x},{y}): {ok}", flush=True)
        return ok

    def click_hist(self, expect_n, x, y, budget=60):
        """Click at (x,y) on the history page; True iff [HIST] show
        n=<expect_n> follows (clear button or a re-rendered page)."""
        m = len(self.serial())
        seat_click(self.mon, x, y)
        ok = self.wait_for("[HIST] show n=", budget, m)
        time.sleep(2)
        n = hist_show_n(self.serial()[m:])
        print(f"{self.name} click_hist at ({x},{y}): shown={ok} n={n} want={expect_n}", flush=True)
        return ok and n == expect_n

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


def requests_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


HIST_SHOW = re.compile(r"\[HIST\] show n=([0-9a-fA-F]+)")


def hist_show_n(text):
    m = list(HIST_SHOW.finditer(text))
    return int(m[-1].group(1), 16) if m else None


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


def part_file(disk):
    pf = disk + ".part"
    if os.path.exists(pf):
        os.remove(pf)
    subprocess.check_call(["dd", f"if={disk}", f"of={pf}", "bs=512",
                           "skip=2048", "status=none"])
    return pf


def part_writeback(disk):
    pf = disk + ".part"
    subprocess.check_call(["dd", f"if={pf}", f"of={disk}", "bs=512",
                           "seek=2048", "conv=notrunc", "status=none"])


def histdb_dump(disk):
    """Host-side read of /WEBDATA/HIST.DB; returns (ok, records) where
    records is a list of (url, title, ts). ok=False when the file is
    absent or fails validation."""
    pf = part_file(disk)
    out = os.path.join(BASE, "histdb.bin")
    r = subprocess.run(["debugfs", "-R", f"dump /WEBDATA/HIST.DB {out}", pf],
                       capture_output=True)
    if r.returncode != 0 or not os.path.exists(out):
        return False, []
    data = open(out, "rb").read()
    if len(data) < 44 or data[:4] != b"HST1":
        return False, []
    ver, n = struct.unpack_from("<II", data, 4)
    if ver != 1 or n > 64 or len(data) != 12 + n * 324 + 32:
        return False, []
    recs = []
    for i in range(n):
        off = 12 + i * 324
        url = data[off:off + 256].split(b"\0", 1)[0].decode("utf-8", "replace")
        title = data[off + 256:off + 320].split(b"\0", 1)[0].decode("utf-8", "replace")
        ts = struct.unpack_from("<I", data, off + 320)[0]
        recs.append((url, title, ts))
    return True, recs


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
    open(os.path.join(SITE, "requests.log"), "w").close()
    hl = open(os.path.join(BASE, "harness.log"), "w", buffering=1)
    sys.stdout = Tee(sys.stdout, hl)
    print(f"harness start wall={time.strftime('%H:%M:%S', time.gmtime())} mono={time.monotonic():.1f}", flush=True)
    slog = open(os.path.join(BASE, "server.log"), "w", buffering=1)
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=slog, stderr=subprocess.STDOUT)
    print(f"server pid={server.pid}", flush=True)
    time.sleep(1)
    pre = subprocess.run(["curl", "-s", "-m", "5",
                          "http://127.0.0.1:19701/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:19701"
    try:
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            for i in range(1, 13):
                checks.append(b1.nav(f"{B}/p{i:02d}.html"))
            # back chain: p12 -> p01, one check per step
            for i in range(11, 0, -1):
                m = len(b1.serial())
                seat_click(b1.mon, *BACK_BTN)
                ok = b1.wait_for(f"[BROWSE] open {B}/p{i:02d}.html", 60, m)
                print(f"B1 back to p{i:02d}: {ok}", flush=True)
                checks.append(ok)
                time.sleep(1)
            # forward chain: p01 -> p12, one check per step
            for i in range(2, 13):
                m = len(b1.serial())
                seat_click(b1.mon, *FWD_BTN)
                ok = b1.wait_for(f"[BROWSE] open {B}/p{i:02d}.html", 60, m)
                print(f"B1 fwd to p{i:02d}: {ok}", flush=True)
                checks.append(ok)
                time.sleep(1)
            checks.append(b1.nav_hist(12))
            s1 = b1.serial()
            print(f"B1 STK max: {stk_max(s1)}", flush=True)
            for tid, v in stk_max(s1).items():
                results.append(f"b1_stk_{tid}=0x{v:x}")
                checks.append(v < 192 * 1024)
            hc = halt_count(s1)
            print("B1 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b1.stop()
            snapshot_requests("boot1")
        # host-side HIST.DB parse only after QEMU stopped (disk quiesced)
        ok, recs = histdb_dump(disk)
        urls_ok = ok and [r[0] for r in recs] == [f"{B}/p{i:02d}.html" for i in range(1, 13)]
        print("B1 histdb urls:", urls_ok, f"n={len(recs)}", flush=True)
        checks.append(urls_ok)
        titles_ok = ok and all(r[1] == f"Page {i:02d}" for i, r in enumerate(recs, 1))
        ts_ok = ok and all(r[2] > 0 for r in recs) and all(
            recs[i][2] <= recs[i + 1][2] for i in range(len(recs) - 1))
        print("B1 histdb titles:", titles_ok, "ts:", ts_ok,
              [r[2] for r in recs][:3], flush=True)
        checks.append(titles_ok and ts_ok)

        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav_hist(12))
            checks.append(b2.click_open(f"{B}/p12.html", *CLICK_NEWEST))
            # the click navigated to p12, which pushes a fresh record
            checks.append(b2.nav_hist(13))
            checks.append(b2.click_hist(0, *CLICK_CLEAR))
            ok = "[HIST] cleared" in b2.serial()
            print("B2 [HIST] cleared seen:", ok, flush=True)
            checks.append(ok)
            s2 = b2.serial()
            print(f"B2 STK max: {stk_max(s2)}", flush=True)
            for tid, v in stk_max(s2).items():
                results.append(f"b2_stk_{tid}=0x{v:x}")
                checks.append(v < 192 * 1024)
            hc2 = halt_count(s2)
            print("B2 halt signatures:", hc2, flush=True)
            checks.append(hc2 == 0)
        finally:
            b2.stop()
            snapshot_requests("boot2")
        ok2, recs2 = histdb_dump(disk)
        print("B2 histdb after clear:", ok2, f"n={len(recs2)}", flush=True)
        checks.append(ok2 and len(recs2) == 0)

        # corrupt HIST.DB host-side (o181 pattern: rm first -- debugfs
        # `write` silently no-ops over an existing file -- then verify
        # the garbage really landed before booting).
        with open("/tmp/o197-garbage.bin", "wb") as f:
            f.write(b"\xAA" * 64)
        pf = part_file(disk)
        subprocess.run(["debugfs", "-w", "-R", "rm /WEBDATA/HIST.DB", pf],
                       capture_output=True)
        r = subprocess.run(["debugfs", "-w", "-R",
                            "write /tmp/o197-garbage.bin /WEBDATA/HIST.DB", pf],
                           capture_output=True, text=True)
        print("corrupt write rc:", r.returncode, flush=True)
        part_writeback(disk)
        pf2 = part_file(disk)
        out = os.path.join(BASE, "corrupt-preboot-HIST.DB.bin")
        subprocess.run(["debugfs", "-R", f"dump /WEBDATA/HIST.DB {out}", pf2],
                       capture_output=True)
        data = open(out, "rb").read()
        cok = len(data) == 64 and data == b"\xAA" * 64
        print(f"corrupt verify: size={len(data)} ok={cok}", flush=True)
        checks.append(cok)

        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            ok = b3.nav_hist(0)
            corrupt_seen = "[HIST] load corrupt, empty" in b3.serial()
            print("B3 corrupt fallback line:", corrupt_seen, flush=True)
            checks.append(ok and corrupt_seen)
            s3 = b3.serial()
            print(f"B3 STK max: {stk_max(s3)}", flush=True)
            for tid, v in stk_max(s3).items():
                results.append(f"b3_stk_{tid}=0x{v:x}")
                checks.append(v < 192 * 1024)
            hc3 = halt_count(s3)
            print("B3 halt signatures:", hc3, flush=True)
            checks.append(hc3 == 0)
        finally:
            b3.stop()
            snapshot_requests("boot3")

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
        server.terminate()


if __name__ == "__main__":
    main()
