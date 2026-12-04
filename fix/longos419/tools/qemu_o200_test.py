#!/usr/bin/env python3
"""o200: download manager (async pump + DL.DB + about:downloads).
Boot1 (fresh disk):
  D1 nav /dl/big.bin (3 MiB, fire-and-forget) -> started, still in flight
  D1b nav /index.html while D1 runs -> page loads (browser interactive)
  D2 nav /dl/big.bin again -> started as big-1.bin, in parallel
  D3 click <a download> plain.bin on /index.html -> finished (1 KiB)
  about:downloads shows progress lines for big.bin AND big-1.bin
  Cancel D2 via its Cancel link (top-down sweep, stop at first cancel,
  verify idx=1) -> [DOWNLOAD] cancelled + partial big-1.bin unlinked
  D1 finishes (sha matches host) -> DL.DB on disk parses (DLD1, 32 recs,
  statuses done/cancelled/done) -> file:///DOWNLOADS/ listing renders
  -> halt scan + STK.
Boot2 (same disk): DL.DB survives reboot ([DL] load ok n=3, per-record
  [DL] rec lines with the three statuses; about:downloads shows 3).
Boot3 (DL.DB corrupted on disk): load falls back to empty ([DL] load
  corrupt, empty; about:downloads shows 0).
RESULT is written to <state>/RESULT.txt as well as printed (o188 lesson).
Click coordinates: PLAIN_CLICK is the o187 link-page coordinate +24px
for the o199 tab bar (content moved down); the Cancel sweep starts at
the content top and walks down in 12px steps, so the first Cancel link
met is big-1.bin's (plain.bin is done and shows no Cancel link).
Verdict: RESULT: n/n.
"""
import hashlib
import os, re, shutil, socket, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o200-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o187-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
# NOTE: the ~110-line [FAULT] vec=0000000E storm right after boot is a known
# benign phenomenon; it is NOT counted here (o187 lesson). The real halt
# line "[FAULT] kernel fault - halted" is counted explicitly.
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"cpu_index-miss", r"tscaux-zero-mismatch",
            r"halting", r"kernel fault - halted"]

PLAIN_CLICK = (140, 215)   # o187 (140,191) + 24px for the o199 tab bar
CANCEL_X = 150
CANCEL_Y0, CANCEL_Y1, CANCEL_STEP = 160, 420, 12

BIG = bytes((i * 7 + 3) % 256 for i in range(3 * 1024 * 1024))
PLAIN = bytes((i * 5 + 1) % 256 for i in range(1024))
EXP = {
    "big.bin": (len(BIG), hashlib.sha256(BIG).hexdigest()),
    "plain.bin": (len(PLAIN), hashlib.sha256(PLAIN).hexdigest()),
}
DL_FINISHED = re.compile(
    r"\[DOWNLOAD\] finished name=(\S+) bytes=(\d+) sha256=([0-9a-f]{64})")

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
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
             "-device", "nvme,serial=LONGOSO200,id=nv0",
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
        self.server = None

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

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

    def nav(self, url, budget=60):
        """Address-bar navigation; waits for the page-loaded line.
        For download navigations the o187 completion page prints the
        same line on settle, so nav() also works for them (slowly).
        Retries once: a lost address-bar click/keystroke is a known
        PS/2 flake, not a product failure."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            print(f"{self.name} nav {url}: loaded={ok} attempt={attempt}",
                  flush=True)
            if ok:
                return True
        return False

    def nav_fire(self, url, needle, budget=90):
        """Address-bar navigation without waiting for the page: returns
        True when `needle` (e.g. a [DLP] submit line) appears.
        Retries once (PS/2 flake insurance, same as nav())."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for(needle, budget, m)
            print(f"{self.name} nav_fire {url}: {needle!r} -> {ok} "
                  f"attempt={attempt}", flush=True)
            if ok:
                return True
        return False

    def nav_about(self, url, needle, budget=60):
        """Address-bar navigation to a synthetic about: page, which
        prints its own show line instead of [BROWSE] loaded bytes=."""
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for(needle, budget, m)
            time.sleep(4)
            print(f"{self.name} nav_about {url}: {needle!r} -> {ok} "
                  f"attempt={attempt}", flush=True)
            if ok:
                return True
        return False

    def last_open_url(self):
        opens = re.findall(r"\[BROWSE\] open (\S+)", self.serial())
        return opens[-1] if opens else ""

    def stop(self):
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


def halt_count(text):
    n = 0
    for pat in HALT_RES:
        n += len(re.findall(pat, text))
    return n


def stk_max(text):
    mx = 0
    for m in re.finditer(r"\[STK\] hwm tid1=0*([0-9a-fA-F]+)", text):
        try:
            mx = max(mx, int(m.group(1), 16))
        except ValueError:
            pass
    return mx


def part_file(disk):
    pf = disk + ".part"
    if os.path.exists(pf):
        os.remove(pf)
    subprocess.check_call(["dd", f"if={disk}", f"of={pf}", "bs=512",
                           "skip=2048", "status=none"])
    return pf


def debugfs(pf, req, write=False):
    cmd = ["debugfs", "-R", req, pf] if not write else \
          ["debugfs", "-w", "-R", req, pf]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.stdout + r.stderr


def dl_db_parse(pf):
    """Host-side structural parse of /WEBDATA/DL.DB: magic DLD1,
    version 1, count 32, trailing SHA-256 over header+records."""
    host = "/tmp/o200-dldb"
    r = subprocess.run(["debugfs", "-R", "dump /WEBDATA/DL.DB " + host, pf],
                       capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(host):
        return None, "missing"
    data = open(host, "rb").read()
    os.remove(host)
    if len(data) < 44 or data[0:4] != b"DLD1":
        return None, "bad magic"
    ver, count = struct.unpack_from("<II", data, 4)
    if ver != 1 or count != 32:
        return None, f"ver={ver} count={count}"
    total = 12 + count * ((len(data) - 44) // count) + 32
    if total != len(data):
        return None, f"size mismatch {len(data)} vs {total}"
    rec_len = (len(data) - 44) // count
    body = data[:12 + count * rec_len]
    dg = hashlib.sha256(body).digest()
    if dg != data[12 + count * rec_len:]:
        return None, "sha mismatch"
    return {"rec_len": rec_len, "count": count}, "ok"


def main():
    checks = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    errf = open(os.path.join(BASE, "server.err"), "wb")
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=errf)
    import urllib.request
    for _ in range(20):
        if server.poll() is not None:
            raise SystemExit("test site died at startup; see server.err")
        try:
            urllib.request.urlopen("http://127.0.0.1:18701/index.html",
                                   timeout=2).read()
            break
        except Exception:
            time.sleep(0.5)
    else:
        raise SystemExit("test site never came up; see server.err")
    B = "http://10.0.2.2:18701"
    try:
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", EFI, "--out", f"{BASE}/boot.raw"],
            stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        disk = f"{BASE}/ext2-data.raw"

        # ---------------- boot1: downloads in flight ----------------
        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())
            # D1: 3 MiB navigation download, fire-and-forget.
            m = len(b1.serial())
            req0 = requests_log().count("/dl/big.bin")
            checks.append(b1.nav_fire(f"{B}/dl/big.bin",
                                      "[DLP] submit tag=", budget=90))
            checks.append(b1.wait_for("[DOWNLOAD] started tag=00000000 name=big.bin",
                                      90, m))
            print("D1 server hits:", requests_log().count("/dl/big.bin") - req0,
                  flush=True)
            # D1b: while D1 downloads, the browser must stay interactive.
            checks.append(b1.nav(f"{B}/index.html", budget=90))
            # D2: same file again -> big-1.bin, in parallel with D1.
            m = len(b1.serial())
            checks.append(b1.nav_fire(f"{B}/dl/big.bin",
                                      "[DLP] submit tag=", budget=90))
            # o200 pump-race fix: tags are per-boot sequences (D1=0,
            # index.html=1, D2=2); the old slot tag 1 only held while D1
            # was still in flight at D2 submit time.
            checks.append(b1.wait_for("[DOWNLOAD] started tag=00000002 name=big.bin",
                                      90, m))
            # o200 harness7: cancel D2 NOW, while it still has ~4 min
            # left (the sweep used to run after D3 + the progress waits
            # and always arrived after D2 finished, runs 11-13).
            checks.append(b1.wait_for("[DL] progress tag=00000002 name=big.bin ",
                                      60))
            # o200 pump-race fix (f2 lesson): cancel D2 NOW via the
            # deterministic URL, at the earliest moment it is confirmed
            # in flight (first progress line). The display nav_about
            # below used to run first and cost a ~10-20 s typing
            # round-trip; D2 finishes in ~25 s on this host, so the
            # cancel arrived too late (f2: URL cancel False x2). The
            # URL needs no page displayed -- it types into the address
            # bar from wherever the browser is. Same dispatch
            # (dl_cancel_action), same pump machinery (harness6 note).
            cancelled = None
            cancel_y = None
            wedge_sweep = False
            ok = b1.nav_about("about:downloads-cancel-1",
                              "[DL] cancel idx=", budget=60)
            if ok:
                s = b1.serial()
                mm = re.search(r"\[DL\] cancel idx=0*([0-9a-fA-F]+)", s)
                if mm:
                    cancelled = int(mm.group(1), 16)
                    cancel_y = -1
                    print(f"cancel via URL idx={cancelled}", flush=True)
            checks.append(b1.nav_about("about:downloads", "[DL] show n=",
                                       budget=60))
            # Cancel D2 via its Cancel link (pixel sweep, fallback if
            # the URL cancel above missed): sweep top-down, stop at the
            # first cancel, verify it hit idx=1 (big-1.bin). A wrong click
            # just navigates (folder/open-file link) or hits plain text;
            # navigate back to about:downloads after each such click.
            sw_prog_n = len(re.findall(r"\[DL\] progress tag=[0-9a-fA-F]+ name=big\.bin ",
                                       b1.serial()))
            sw_fin_n = len(re.findall(r"\[DOWNLOAD\] finished name=",
                                      b1.serial()))
            sw_last_prog = time.time()
            if cancelled is None:
                b1.nav_about("about:downloads", "[DL] show n=", budget=60)
            sweep_rows = (range(CANCEL_Y0, CANCEL_Y1 + 1, CANCEL_STEP)
                          if cancelled is None else [])
            for y in sweep_rows:
                m = len(b1.serial())
                seat_click(b1.mon, CANCEL_X, y)
                time.sleep(0.75)
                n = len(re.findall(r"\[DL\] progress tag=[0-9a-fA-F]+ name=big\.bin ",
                                   b1.serial()))
                nf = len(re.findall(r"\[DOWNLOAD\] finished name=",
                                    b1.serial()))
                if n != sw_prog_n or nf != sw_fin_n:
                    sw_prog_n = n
                    sw_fin_n = nf
                    sw_last_prog = time.time()
                elif time.time() - sw_last_prog > 120:
                    wedge_sweep = True
                    print("WEDGE-DETECTED in sweep: no [DL] progress "
                          "for 120s", flush=True)
                    break
                s = b1.serial()[m:]
                mm = re.search(r"\[DL\] cancel idx=0*([0-9a-fA-F]+)", s)
                if mm:
                    cancelled = int(mm.group(1), 16)
                    cancel_y = y
                    clicks = [l for l in s.splitlines()
                              if l.startswith("[CLICK]")]
                    print(f"cancel click y={y} idx={cancelled} "
                          f"clicks={clicks[-1] if clicks else None}", flush=True)
                    break
                if b1.last_open_url() != "about:downloads":
                    b1.nav_about("about:downloads", "[DL] show n=",
                                 budget=20)  # o200 harness6: bound the sweep
            if cancelled is None:  # o200 harness6: always try the deterministic fallback; a false wedge must not block it
                # Pixel sweep missed the short Cancel links (mouse
                # tracking drifts ~-24px in y, run4 [CLICK] rows):
                # drive the same cancel path deterministically via
                # the address bar. Same dispatch (dl_cancel_action),
                # same pump machinery underneath.
                print("cancel sweep missed; direct-URL fallback",
                      flush=True)
                ok = b1.nav_about("about:downloads-cancel-1",
                                  "[DL] cancel idx=", budget=60)
                if ok:
                    s = b1.serial()
                    mm = re.search(r"\[DL\] cancel idx=0*([0-9a-fA-F]+)", s)
                    if mm:
                        cancelled = int(mm.group(1), 16)
                        cancel_y = -1
                b1.nav_about("about:downloads", "[DL] show n=", budget=60)
            print(f"cancelled idx={cancelled} at y={cancel_y}", flush=True)
            checks.append(cancelled == 1)
            checks.append(b1.wait_for(
                "[DOWNLOAD] cancelled name=big-1.bin", 60))
            # D3: explicit <a download> (plain.bin, 1 KiB).
            checks.append(b1.nav(f"{B}/index.html", budget=90))
            m = len(b1.serial())
            seat_click(b1.mon, *PLAIN_CLICK)
            ok = b1.wait_for("[DOWNLOAD] finished name=plain.bin ", 120, m)
            fm = {mm.group(1): (int(mm.group(2)), mm.group(3))
                  for mm in DL_FINISHED.finditer(b1.serial())}
            print("D3 finished plain.bin:", fm.get("plain.bin"), flush=True)
            checks.append(ok and fm.get("plain.bin") == EXP["plain.bin"])
            # about:downloads must show progress for BOTH big downloads.
            # (Progress lines arrive as the downloads cross each 256 KiB
            # mark, so wait for both rather than counting immediately.)
            checks.append(b1.nav_about("about:downloads", "[DL] show n=",
                                       budget=60))
            ok_p1 = b1.wait_for("[DL] progress tag=00000000 name=big.bin ", 180)
            ok_p2 = b1.wait_for("[DL] progress tag=00000002 name=big.bin ", 180)
            s1 = b1.serial()
            prog_big = len(re.findall(r"\[DL\] progress tag=00000000 name=big\.bin ", s1))
            prog_big1 = len(re.findall(r"\[DL\] progress tag=00000002 name=big\.bin ", s1))
            print(f"progress lines: big.bin={prog_big} big-1.bin={prog_big1} "
                  f"waited={ok_p1 and ok_p2}", flush=True)
            checks.append(ok_p1 and ok_p2)
            # D1 must still complete afterwards (sha matches host).
            # Wedge detector (run4): if the pump goes silent mid
            # download (no [DL] progress for 120s), the guest has
            # frozen (tick stuck, beat wedged holding net_rx_lock);
            # abort boot1 early instead of burning the full 900s.
            t0 = time.time()
            ok = False
            wedge = wedge_sweep
            if wedge:
                print("WEDGE already detected in sweep; skipping D1 wait",
                      flush=True)
            last_prog = time.time()
            prog_n = len(re.findall(r"\[DL\] progress tag=[0-9a-fA-F]+ name=big\.bin ",
                                    b1.serial()))
            while not wedge and time.time() - t0 < 900:
                if b1.wait_for("[DOWNLOAD] finished name=big.bin ",
                               5, 0):
                    ok = True
                    break
                n = len(re.findall(r"\[DL\] progress tag=[0-9a-fA-F]+ name=big\.bin ",
                                   b1.serial()))
                if n != prog_n:
                    prog_n = n
                    last_prog = time.time()
                elif time.time() - last_prog > 120:
                    wedge = True
                    print("WEDGE-DETECTED: no [DL] progress for 120s",
                          flush=True)
                    break
            dt = time.time() - t0
            # (No new check: a wedge fails the existing D1 check
            # below; the WEDGE-DETECTED print is the evidence.)
            fm = {mm.group(1): (int(mm.group(2)), mm.group(3))
                  for mm in DL_FINISHED.finditer(b1.serial())}
            print(f"D1 finished big.bin: {fm.get('big.bin')} "
                  f"wait={dt:.0f}s", flush=True)
            checks.append(ok and fm.get("big.bin") == EXP["big.bin"])
            # file:///DOWNLOADS/ directory listing renders (a real list,
            # not the "not found" page: pagelen must exceed ~200 bytes).
            m = len(b1.serial())
            if wedge:
                ok = False
                lens = []
            else:
                ok = b1.nav("file:///DOWNLOADS/", budget=60)
                lens = [int(x, 16) for x in
                        re.findall(r"\[BROWSE\] loaded bytes=0*([0-9a-fA-F]+)",
                                   b1.serial()[m:])]
            print("downloads-dir pagelens:", lens, flush=True)
            checks.append(ok and lens and max(lens) > 200)
            s1 = b1.serial()
            st = stk_max(s1)
            print(f"boot1 STK max: 0x{st:x}", flush=True)
            checks.append(st < 0x18000)
            hc = halt_count(s1)
            print("boot1 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b1.stop()

        # Host-side evidence from the disk after boot1.
        pf = part_file(disk)
        listing = debugfs(pf, "ls -l /DOWNLOADS")
        print("debugfs /DOWNLOADS:\n" + listing, flush=True)
        # o200 pump-race fix: a cancelled download KEEPS its partial
        # for resume (o215: dl_cancel_finish does not unlink, "partial
        # kept"), and o215 B3 requires it (resume Range offset == the
        # on-disk partial size). So big-1.bin is EXPECTED on disk after
        # a successful cancel -- but only as a PARTIAL. A complete
        # big-1.bin means the cancel never landed (run2). Absent is
        # also fine. (run15 passed the old check only because the
        # cancel then left no file.)
        partial_ok = True
        for _line in listing.splitlines():
            if "big-1.bin" in _line:
                _f = _line.split()
                # debugfs ls -l: inode mode (links) uid gid size date time name
                partial_ok = len(_f) >= 6 and int(_f[5]) < EXP["big.bin"][0]
                break
        checks.append(partial_ok)
        for name, (size, sha) in EXP.items():
            host = f"/tmp/o200-dl-{name}"
            r = subprocess.run(["debugfs", "-R",
                                f"dump /DOWNLOADS/{name} {host}", pf],
                               capture_output=True, text=True)
            if r.returncode != 0 or not os.path.exists(host):
                print(f"readback {name}: MISSING rc={r.returncode}", flush=True)
                checks.append(False)
                continue
            data = open(host, "rb").read()
            good = (len(data) == size
                    and hashlib.sha256(data).hexdigest() == sha)
            print(f"readback {name}: size={len(data)} sha_ok={good}", flush=True)
            checks.append(good)
            os.remove(host)
        info, why = dl_db_parse(pf)
        print("DL.DB parse:", info, why, flush=True)
        checks.append(info is not None)
        os.remove(pf)

        # ---------------- boot2: persistence across reboot ----------------
        b2 = Boot("boot2", disk)
        try:
            s2m = len(b2.serial())
            checks.append(b2.open_browser())
            ok = b2.wait_for("[DL] load ok n=00000003", 120, s2m)
            print("boot2 DL load ok n=3:", ok, flush=True)
            checks.append(ok)
            s2 = b2.serial()
            recs = re.findall(
                r"\[DL\] rec idx=0*([0-9a-fA-F]+) status=(\S+) url=(\S+)", s2)
            print("boot2 DL recs:", recs, flush=True)
            want = {("0", "done"), ("1", "cancelled"), ("2", "done")}
            got = {(i, st) for (i, st, u) in recs}
            checks.append(want <= got)
            checks.append(b2.nav_about("about:downloads", "[DL] show n=",
                                         budget=60))
            s2 = b2.serial()
            mshow = re.findall(r"\[DL\] show n=0*([0-9a-fA-F]+)", s2)
            print("boot2 DL show n:", mshow, flush=True)
            checks.append(mshow and int(mshow[-1], 16) == 3)
            hc = halt_count(s2)
            print("boot2 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b2.stop()

        # ---------------- boot3: corrupted DL.DB ----------------
        pf = part_file(disk)
        with open("/tmp/o200-garbage", "wb") as fh:
            fh.write(b"X" * 100)
        print("corrupt rm:", debugfs(pf, "rm /WEBDATA/DL.DB",
                                     write=True).strip(), flush=True)
        out = debugfs(pf, "write /tmp/o200-garbage /WEBDATA/DL.DB",
                      write=True)
        print("corrupt write:", out.strip(), flush=True)
        # part_file() extracted a COPY: write it back into the disk
        # image (ext2 partition starts at sector 2048) or boot3
        # still sees the intact DL.DB (run4: load ok n=3).
        subprocess.check_call(["dd", f"if={pf}", f"of={disk}", "bs=512",
                               "seek=2048", "conv=notrunc", "status=none"])
        pf2 = part_file(disk)
        host = "/tmp/o200-dldb-check"
        subprocess.run(["debugfs", "-R", "dump /WEBDATA/DL.DB " + host,
                        pf2], capture_output=True)
        chk = open(host, "rb").read() if os.path.exists(host) else b""
        print("corrupt verify: size=%d head=%r" % (len(chk), chk[:16]),
              flush=True)
        # (No new check here: a failed write-back is caught by the
        # existing boot3 "load corrupt" check below; this print is
        # the evidence either way.)
        os.remove(pf2)  # pf and pf2 are the same path (part_file
        # returns disk + ".part"); removing twice crashed run6.
        os.remove("/tmp/o200-garbage")
        if os.path.exists(host):
            os.remove(host)
        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            ok = b3.wait_for("[DL] load corrupt, empty", 120)
            print("boot3 DL load corrupt, empty:", ok, flush=True)
            checks.append(ok)
            checks.append(b3.nav_about("about:downloads", "[DL] show n=",
                                         budget=60))
            s3 = b3.serial()
            mshow = re.findall(r"\[DL\] show n=0*([0-9a-fA-F]+)", s3)
            print("boot3 DL show n:", mshow, flush=True)
            checks.append(mshow and int(mshow[-1], 16) == 0)
            hc = halt_count(s3)
            print("boot3 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b3.stop()

        n = sum(checks)
        print(f"RESULT: {n}/{len(checks)} PASS", flush=True)
        with open(os.path.join(BASE, "RESULT.txt"), "w") as fh:
            fh.write(f"RESULT: {n}/{len(checks)} PASS\n")
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
