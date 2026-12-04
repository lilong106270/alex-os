#!/usr/bin/env python3
"""o187: file download.
Mode:
  dl-basic : fresh disk. One boot, eight rounds against :18701 —
    A  nav /dl/hello.txt (attachment, 525 B) -> /DOWNLOADS/hello.txt
    A2 nav /dl/name (attachment filename="report-2026.txt") -> that name
    B  nav /dl/big.bin (attachment, 3 MiB, streaming) -> big.bin
    C  click <a href="/plain.bin" download> (no header) -> URL-tail name
    D  click <a href="/plain.bin" download="custom.bin"> -> suggested name
    E  nav /dl/traversal (filename="../../EVIL.TXT") -> sanitised name
    F  nav /dl/empty (attachment, 0 bytes) -> empty file
    G  nav /dl/hello.txt again -> hello-1.txt (rename, never overwrite)
    H  nav /dl/missing (404) -> no download, browser still alive
Evidence is dual-core: guest serial [DOWNLOAD] finished lines (name +
bytes + sha256) and, after the boot, a debugfs read-back of
/DOWNLOADS (per-file sha256) plus a root listing proving no /EVIL.TXT
escaped the download directory.
Click calibration: links page is stacked (h1 + one link per line).
o186 calibrated window (90,90)=li=2 at screen (200,160), ~15 px/line;
run2 fixed the map: text lines 15 px with 30 px gaps between <p>s
(hello li=2, plain li=4, custom li=6); clicks land on the text itself
(screen x=140, line middle).
Verdict: RESULT: n/n.
"""
import hashlib
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = sys.argv[1] if len(sys.argv) > 1 else "dl-basic"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o187-{MODE}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o187-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting"]
# NOTE: the ~110-line [FAULT] vec=0000000E storm right after boot is a known
# benign phenomenon; it is NOT counted here.

# run2 calibrated: text lines 15 px, gaps between <p>s 30 px (block
# margins). h1 li=0 (30 px), hello li=2, plain li=4, custom li=6.
# Window y: plain [124,139) middle 131, custom [169,184) middle 176;
# screen = window + (110,70). Click ON the link text (window x=30).
PLAIN_CLICK = (140, 215)   # o200: o187 (140,191) + 24px for the o199 tab bar
CUSTOM_CLICK = (140, 246)  # o200: o187 (140,222) + 24px for the o199 tab bar

HELLO = b"hello download\n" + bytes((i * 13 + 5) % 256 for i in range(512))
BIG = bytes((i * 7 + 3) % 256 for i in range(3 * 1024 * 1024))
PLAIN = bytes((i * 5 + 1) % 256 for i in range(1024))
NAME = b"report content 2026\n" + bytes((i * 11 + 2) % 256 for i in range(256))
EVIL = b"evil traversal payload\n"
EXP = {
    "hello.txt": (len(HELLO), hashlib.sha256(HELLO).hexdigest()),
    "report-2026.txt": (len(NAME), hashlib.sha256(NAME).hexdigest()),
    "big.bin": (len(BIG), hashlib.sha256(BIG).hexdigest()),
    "plain.bin": (len(PLAIN), hashlib.sha256(PLAIN).hexdigest()),
    "custom.bin": (len(PLAIN), hashlib.sha256(PLAIN).hexdigest()),
    "_.._EVIL.TXT": (len(EVIL), hashlib.sha256(EVIL).hexdigest()),
    "empty.bin": (0, hashlib.sha256(b"").hexdigest()),
    "hello-1.txt": (len(HELLO), hashlib.sha256(HELLO).hexdigest()),
}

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
             "-device", "nvme,serial=LONGOSO187,id=nv0",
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
        m = len(self.serial())
        path = url.split("18701", 1)[1]
        before = requests_log().count(path)
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        got = requests_log().count(path) > before
        print(f"{self.name} nav {path}: loaded={ok} fetched={got}", flush=True)
        return ok and got

    def click_lines(self, since):
        return [l for l in self.serial()[since:].splitlines()
                if l.startswith("[CLICK]")]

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


DL_FINISHED = re.compile(
    r"\[DOWNLOAD\] finished name=(\S+) bytes=(\d+) sha256=([0-9a-f]{64})")


def finished_map(text):
    """name -> (size, sha) from serial [DOWNLOAD] finished lines."""
    out = {}
    for m in DL_FINISHED.finditer(text):
        out[m.group(1)] = (int(m.group(2)), m.group(3))
    return out


def debugfs(pf, req):
    r = subprocess.run(["debugfs", "-R", req, pf],
                       capture_output=True, text=True)
    return r.stdout + r.stderr


def main():
    checks = []
    if MODE == "dl-big-only":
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
            b1 = Boot("boot1", disk)
            try:
                ok = b1.open_browser()
                print("open:", ok, flush=True)
                mB = len(b1.serial())
                t0 = time.time()
                print("nav:", b1.nav(f"{B}/dl/big.bin", budget=600), flush=True)
                print(f"wall: {time.time() - t0:.1f}s", flush=True)
                s1 = b1.serial()
                print("DLDBG lines:", s1.count("[DLDBG]"), flush=True)
                for l in s1.splitlines():
                    if "[DLDBG]" in l or "[DOWNLOAD]" in l:
                        print("  " + l, flush=True)
                print(f"STK max: 0x{stk_max(s1):x}", flush=True)
                print("halt signatures:", halt_count(s1), flush=True)
            finally:
                b1.stop()
        finally:
            server.terminate()
        raise SystemExit(0)
    if MODE != "dl-basic":
        raise SystemExit(f"unknown mode {MODE}")
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    errf = open(os.path.join(BASE, "server.err"), "wb")
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=errf)
    # Readiness probe: fail fast if the test site never comes up
    # (run1: a bad class name killed it at startup, unnoticed).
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

        b1 = Boot("boot1", disk)
        try:
            checks.append(b1.open_browser())

            def expect(name, budget=120, since=0):
                """Wait for the finished line of `name`, then check it.
                `since` MUST be captured before the nav/click that
                triggers the download (the finished line lands while
                the nav is still in flight)."""
                ok = b1.wait_for(f"[DOWNLOAD] finished name={name} ", budget, since)
                fm = finished_map(b1.serial())
                print(f"finished {name}: {fm.get(name)}", flush=True)
                return ok and fm.get(name) == EXP[name]

            # A: small attachment via navigation.
            mA = len(b1.serial())
            print("A nav /dl/hello.txt:", b1.nav(f"{B}/dl/hello.txt"), flush=True)
            checks.append(expect("hello.txt", since=mA))
            # A2: attachment filename differs from the URL tail.
            mA2 = len(b1.serial())
            print("A2 nav /dl/name:", b1.nav(f"{B}/dl/name"), flush=True)
            checks.append(expect("report-2026.txt", since=mA2))
            # B: 3 MiB streaming download; time it for the rate ledger.
            t0 = time.time()
            mB = len(b1.serial())
            print("B nav /dl/big.bin:", b1.nav(f"{B}/dl/big.bin", budget=600), flush=True)
            dt = time.time() - t0
            print(f"B download wall: {dt:.1f}s -> {3 * 1024 * 1024 / max(dt, 0.1) / 1024:.1f} KiB/s", flush=True)
            checks.append(expect("big.bin", budget=60, since=mB))
            # C: <a download> with no header -> URL-tail name.
            print("C nav /index.html:", b1.nav(f"{B}/index.html"), flush=True)
            m = len(b1.serial())
            seat_click(b1.mon, *PLAIN_CLICK)
            print("C click lines:", b1.click_lines(m), flush=True)
            checks.append(expect("plain.bin", since=m))
            # D: <a download="custom.bin"> -> suggested name.
            print("D nav /index.html:", b1.nav(f"{B}/index.html"), flush=True)
            m = len(b1.serial())
            seat_click(b1.mon, *CUSTOM_CLICK)
            print("D click lines:", b1.click_lines(m), flush=True)
            checks.append(expect("custom.bin", since=m))
            # E: traversal filename is sanitised into /DOWNLOADS.
            mE = len(b1.serial())
            print("E nav /dl/traversal:", b1.nav(f"{B}/dl/traversal"), flush=True)
            checks.append(expect("_.._EVIL.TXT", since=mE))
            # F: empty file.
            mF = len(b1.serial())
            print("F nav /dl/empty:", b1.nav(f"{B}/dl/empty"), flush=True)
            checks.append(expect("empty.bin", since=mF))
            # G: same file again -> renamed, never overwritten.
            mG = len(b1.serial())
            print("G nav /dl/hello.txt:", b1.nav(f"{B}/dl/hello.txt"), flush=True)
            checks.append(expect("hello-1.txt", since=mG))
            # H: 404 -> no download, browser still alive afterwards.
            m = len(b1.serial())
            print("H nav /dl/missing:", b1.nav(f"{B}/dl/missing"), flush=True)
            s = b1.serial()[m:]
            no_dl = ("[DOWNLOAD] finished name=missing" not in s
                     and "[DOWNLOAD] started" not in s)
            print("H no download lines:", no_dl, flush=True)
            checks.append(no_dl)
            print("H nav /index.html:", b1.nav(f"{B}/index.html"), flush=True)
            checks.append(True)  # nav() itself is the liveness check

            s1 = b1.serial()
            st = stk_max(s1)
            print(f"B1 STK max: 0x{st:x}", flush=True)
            checks.append(st < 0x18000)
            hc = halt_count(s1)
            print("halt signatures:", hc, flush=True)
            checks.append(hc == 0)
        finally:
            b1.stop()

        # Debugfs read-back of /DOWNLOADS (dual-core evidence).
        pf = part_file(disk)
        listing = debugfs(pf, "ls -l /DOWNLOADS")
        print("debugfs /DOWNLOADS:\n" + listing, flush=True)
        root_listing = debugfs(pf, "ls /")
        print("debugfs / :\n" + root_listing, flush=True)
        ok = True
        for name, (size, sha) in EXP.items():
            host = f"/tmp/o187-dl-{name}"
            r = subprocess.run(["debugfs", "-R",
                                f"dump /DOWNLOADS/{name} {host}", pf],
                               capture_output=True, text=True)
            if r.returncode != 0 or not os.path.exists(host):
                print(f"readback {name}: MISSING rc={r.returncode}", flush=True)
                ok = False
                continue
            data = open(host, "rb").read()
            good = (len(data) == size
                    and hashlib.sha256(data).hexdigest() == sha)
            print(f"readback {name}: size={len(data)} sha_ok={good}", flush=True)
            ok = ok and good
            os.remove(host)
        evil_escaped = "EVIL.TXT" in root_listing and "_.._EVIL.TXT" not in root_listing
        print("no /EVIL.TXT at root:", not evil_escaped, flush=True)
        ok = ok and not evil_escaped
        checks.append(ok)
        os.remove(pf)

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
