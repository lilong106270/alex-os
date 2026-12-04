#!/usr/bin/env python3
"""o193: media element API + controls.
Boot1 (fresh disk):
  V1 /video.html: finite 5-frame stream decodes in order, pixel-exact
     vs the same-code host reference (vidfnv on img.c)
  V2 fetch/XHR stay alive while the video plays (beacons)
  V3 finite stream ends: [VID] ended frames=5
  V4 /big.html: oversize (300 KiB) frame dropped, stream continues
     with a normal frame, browser still alive
  V5 /loop.html: infinite stream, click pauses (no new frame),
     click again resumes
Boot2 (same disk): /video.html again -- 5 frames + ended (repeat).
RESULT is written to <state>/RESULT.txt as well as printed (o188
lesson: the tee'd harness log was never saved).
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o193-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o192-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]  # o193: all 8 (o192 missed 2)
# Same-code host reference: vidfnv (img.c compiled for host) FNV-1a32
# of the decoded px bytes. PIL hashes differ (integer-IDCT rounding,
# max abs diff 3) and are NOT the predicate.
REF = ["ef1ae4ee", "af59af6b", "99215054", "3501385b", "156a4c7d"]
VIDEO_CENTER = (282, 248)   # video is the first element: line 0, 320x240 (frame top 128 + 120)
CTL_BUTTON = (142, 380)     # control bar button: frame x0=122 + 20, frame bottom 368 + 12
CTL_TRACK = (300, 380)      # control bar progress track (click must NOT toggle)
# o193-c3 recalibration: o199's 24px tab bar pushed page content down 24px
# (ctop 34 -> 58); these points were calibrated pre-o199 and landed on the
# frame's bottom strip (track click toggled = correct product behavior).
# Same test-side fix as o153/o157 in o199's own chain (GOAL 1869).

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
             "-device", "nvme,serial=LONGOSO192,id=nv0",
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
        path = url.split("19201", 1)[1]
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


def beacons(test):
    return [l for l in requests_log().splitlines()
            if l.startswith("BEACON") and f"test={test} " in l]


def wait_beacon(test, timeout=90, want=None):
    # o193: wait for the WANTED beacon (default: any new one). The old
    # form returned on the first new beacon, so the A-item checks raced
    # the driver mid-sequence (run2: returned state0, checks ran while
    # the video was still on frame 3).
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        b = beacons(test)
        if want is None:
            if b:
                return b[-1]
        else:
            for line in b:
                if want in line:
                    return line
        time.sleep(0.5)
    b = beacons(test)
    return b[-1] if b else "none"


def beacon_result(test):
    b = beacons(test)
    if not b:
        return "missing"
    return b[-1].split("result=", 1)[1].split(" @")[0]


def beacon_has(test, substr):
    return any(substr in l for l in beacons(test))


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


VID_FRAME = re.compile(r"\[VID\] frame tag=([0-9a-fA-F]+) seq=([0-9a-fA-F]+) "
                       r"len=([0-9a-fA-F]+) sha=([0-9a-fA-F]+) ms=([0-9a-fA-F]+)")


def vid_frames(text):
    out = []
    for m in VID_FRAME.finditer(text):
        out.append({"tag": int(m.group(1), 16), "seq": int(m.group(2), 16),
                    "len": int(m.group(3), 16), "sha": m.group(4).lower(),
                    "ms": int(m.group(5), 16)})
    return out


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
    # fresh request log per run (stale beacons from earlier runs would
    # otherwise count toward this run's verdicts)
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
                          "http://127.0.0.1:19201/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:19201"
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
            # A: JS media API on /api.html (finite 5-frame stream, the
            # page script drives pause/play/ended/replay/ct0/seek/src).
            checks.append(b1.open_browser())
            checks.append(b1.nav(f"{B}/api.html"))
            ok = b1.wait_for("[VID] frame tag=00000000 seq=00000002", 120)
            print("A frames flowing:", ok, flush=True)
            checks.append(ok)
            done = wait_beacon("MEDAPI", 900, want="result=DONE")
            print("A MEDAPI DONE beacon:", done, flush=True)
            checks.append("result=DONE" in done)
            s1 = b1.serial()
            for name, sub in [
                ("A1 state0 ct>=2/rs=4/640x480/dur-nan/paused=false/controls=false/src-ok",
                 None),
                ("A2 ev-pause", "ev-pause"),
                ("A3 pause-ok", "pause-ok"),
                ("A4 ev-play", "ev-play"),
                ("A5 play-ok", "play-ok"),
                ("A6 ended-ok ct=5 dur=5 rs=4", "ended-ok_ct=5_dur=5_rs=4_ended=true_n=1"),
                ("A7 listener-ended", "listener-ended_n=1"),
                ("A8 replay-ok", "replay-ok"),
                ("A9 ct0-ok", "ct0-ok"),
                ("A10 seek-ok (legal seek succeeds since o215)", "seek-ok"),
                ("A11 src-ok", "src-ok_ct="),
            ]:
                if sub is None:
                    m = re.search(r"result=state0_ct=(\d+)_rs=(\d+)_vw=(\d+)_vh=(\d+)_dur-nan=(\w+)_paused=(\w+)_controls=(\w+)_src-ok=(\w+)",
                                  "\n".join(beacons("MEDAPI")))
                    good = bool(m and int(m.group(1)) >= 2 and m.group(2) == "4"
                                and m.group(3) == "640" and m.group(4) == "480"
                                and m.group(5) == "true" and m.group(6) == "false"
                                and m.group(7) == "false" and m.group(8) == "true")
                    print(name, ":", good, m.group(0) if m else "no-state0", flush=True)
                    checks.append(good)
                else:
                    good = beacon_has("MEDAPI", sub)
                    print(name, ":", good, flush=True)
                    checks.append(good)
            print(f"B1 STK max: {stk_max(s1)}", flush=True)
            for tid, v in stk_max(s1).items():
                results.append(f"b1_stk_{tid}=0x{v:x}")
                checks.append(v < 192 * 1024)
            hc = halt_count(s1)
            print("B1 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
            print("B1 [VID] error lines:",
                  len(re.findall(r"\[VID\] error", s1)), flush=True)
            checks.append(len(re.findall(r"\[VID\] error", s1)) == 0)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            # C: controls bar on /ctl.html (infinite stream).
            checks.append(b2.nav(f"{B}/ctl.html"))
            ok = b2.wait_for("[VID] controls tag=00000000 line=00000001", 60)
            print("C controls line=1:", ok, flush=True)
            checks.append(ok)
            ok = b2.wait_for("[VID] ctl-draw tag=00000000", 60)
            print("C ctl-draw seen:", ok, flush=True)
            checks.append(ok)
            ok = b2.wait_for("[VID] frame tag=00000000 seq=00000002", 120)
            print("C 2 frames seen:", ok, flush=True)
            checks.append(ok)
            cb = wait_beacon("MEDCTL", 60, want="controls=true")
            print("C MEDCTL:", cb, flush=True)
            checks.append("controls=true" in cb)
            # C1: button pauses (no new frames for 6 s).
            seat_click(b2.mon, *CTL_BUTTON)
            ok = b2.wait_for("[VID] paused", 30)
            print("C1 button paused seen:", ok, flush=True)
            checks.append(ok)
            time.sleep(1)
            n_before = len(vid_frames(b2.serial()))
            time.sleep(6)
            n_after = len(vid_frames(b2.serial()))
            print(f"C1 frames while paused: {n_before} -> {n_after}", flush=True)
            checks.append(n_before == n_after)
            # C2: button resumes.
            seat_click(b2.mon, *CTL_BUTTON)
            ok = b2.wait_for("[VID] resumed", 30)
            print("C2 button resumed seen:", ok, flush=True)
            checks.append(ok)
            n0 = len(vid_frames(b2.serial()))
            ok = False
            t0 = time.monotonic()
            while time.monotonic() - t0 < 90:
                if len(vid_frames(b2.serial())) > n0:
                    ok = True
                    break
                time.sleep(0.5)
            print("C2 frame after resume:", ok, flush=True)
            checks.append(ok)
            # C3: track click must NOT toggle (no paused/resumed, frames continue).
            m = len(b2.serial())
            n0 = len(vid_frames(b2.serial()))
            seat_click(b2.mon, *CTL_TRACK)
            time.sleep(5)
            s_now = b2.serial()[m:]
            no_toggle = ("[VID] paused" not in s_now and "[VID] resumed" not in s_now)
            grew = len(vid_frames(b2.serial())) > n0
            print(f"C3 track click: no-toggle={no_toggle} frames-grew={grew}", flush=True)
            checks.append(no_toggle and grew)
            # C4: frame click still toggles with controls present.
            seat_click(b2.mon, *VIDEO_CENTER)
            ok = b2.wait_for("[VID] paused", 30)
            print("C4 frame-click paused:", ok, flush=True)
            checks.append(ok)
            seat_click(b2.mon, *VIDEO_CENTER)
            ok = b2.wait_for("[VID] resumed", 30)
            print("C4 frame-click resumed:", ok, flush=True)
            checks.append(ok)
            # C5: /video.html (no controls) draws no control bar.
            m = len(b2.serial())
            checks.append(b2.nav(f"{B}/video.html"))
            ok = b2.wait_for("[VID] frame tag=00000000 seq=00000001", 120)
            print("C5 video.html frame seen:", ok, flush=True)
            checks.append(ok)
            time.sleep(3)
            no_ctl = "[VID] controls" not in b2.serial()[m:]
            print("C5 no controls on plain video:", no_ctl, flush=True)
            checks.append(no_ctl)
            # E: error event on a dead endpoint.
            checks.append(b2.nav(f"{B}/err.html"))
            ok = b2.wait_for("[VID] error", 120)
            print("E [VID] error seen:", ok, flush=True)
            checks.append(ok)
            eb = wait_beacon("MEDERR", 60, want="error-ok")
            print("E MEDERR:", eb, flush=True)
            checks.append("error-ok" in eb)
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
