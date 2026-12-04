#!/usr/bin/env python3
"""o194: <audio> WAV PCM.
Boot1 (fresh disk): /api.html -- a16s.wav (48k stereo 16-bit, 4.0 s)
  full JS API driver (state/pause/play/ended/replay/ct0/seek/src/
  volume/muted -> DONE); the [AUD] open line must match the host
  reference (wavfnv on the same src/wav.c) byte for byte.
Boot2 (same disk): /fmt.html -- one element, src-walk a16m -> a8s ->
  a8m -> badfmt -> badtrunc -> cap.wav; open lines must match the
  host reference (rate/ch/bits/frames/sha/dac), errors must fire.
Boot3 (same disk): /ctl.html -- a8m10.wav (10 s) + controls; the
  harness clicks the audio status line to toggle play/pause.
RESULT is written to <state>/RESULT.txt as well as printed (o188
lesson: the tee'd harness log was never saved).
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUN = sys.argv[1] if len(sys.argv) > 1 else "run1"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o194-{RUN}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o194-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]
# Host reference (wavfnv, same src/wav.c): sha is FNV-1a32 of the
# canonical 16-bit stereo PCM.
REF = {
    "a16s":  {"rate": 0xBB80, "ch": 2, "bits": 0x10, "frames": 0x2EE00, "sha": "90c9dc45", "dac": "none"},
    "a16m":  {"rate": 0x5622, "ch": 1, "bits": 0x10, "frames": 0x2B11, "sha": "a4cc380d", "dac": "rate-unsupported"},
    "a8s":   {"rate": 0x2B11, "ch": 2, "bits": 0x08, "frames": 0x1588, "sha": "007ca404", "dac": "rate-unsupported"},
    "a8m":   {"rate": 0x1F40, "ch": 1, "bits": 0x08, "frames": 0x07D0, "sha": "0eb2ba65", "dac": "rate-unsupported"},
    "a8m10": {"rate": 0x1F40, "ch": 1, "bits": 0x08, "frames": 0x13880, "sha": "36e1a4c5", "dac": "rate-unsupported"},
}
AUD_LINE = (282, 112)   # audio is the first element: line 0, 16px tall (top ~104)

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
             "-device", "nvme,serial=LONGOSO194,id=nv0",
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
        path = url.split("19401", 1)[1]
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


AUD_OPEN = re.compile(r"\[AUD\] open idx=([0-9a-fA-F]+) rate=([0-9a-fA-F]+) "
                      r"ch=([0-9a-fA-F]+) bits=([0-9a-fA-F]+) frames=([0-9a-fA-F]+) "
                      r"sha=([0-9a-fA-F]+) dac=(\S+)")
AUD_ERR = re.compile(r"\[AUD\] error idx=([0-9a-fA-F]+) (.*)")


def aud_opens(text):
    out = []
    for m in AUD_OPEN.finditer(text):
        out.append({"idx": int(m.group(1), 16), "rate": int(m.group(2), 16),
                    "ch": int(m.group(3), 16), "bits": int(m.group(4), 16),
                    "frames": int(m.group(5), 16), "sha": m.group(6).lower(),
                    "dac": m.group(7)})
    return out


def aud_errors(text):
    return [(int(m.group(1), 16), m.group(2).strip()) for m in AUD_ERR.finditer(text)]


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


def check_open(text, name, idx=0):
    """The idx-th [AUD] open line must match the host reference."""
    opens = aud_opens(text)
    if len(opens) <= idx:
        print(f"open {name}: MISSING (only {len(opens)} opens)", flush=True)
        return False
    o = opens[idx]
    r = REF[name]
    good = (o["rate"] == r["rate"] and o["ch"] == r["ch"] and o["bits"] == r["bits"]
            and o["frames"] == r["frames"] and o["sha"] == r["sha"] and o["dac"] == r["dac"])
    print(f"open {name}: {good} {o}", flush=True)
    return good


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
                          "http://127.0.0.1:19401/api/echo"],
                         capture_output=True, text=True)
    print("site preflight /api/echo:", pre.stdout.strip()[:40], flush=True)
    if "echo-ok" not in pre.stdout:
        raise SystemExit("site preflight failed")
    B = "http://10.0.2.2:19401"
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
            checks.append(b1.nav(f"{B}/api.html"))
            ok = b1.wait_for("[AUD] open idx=00000000", 60)
            print("A [AUD] open seen:", ok, flush=True)
            checks.append(ok)
            done = wait_beacon("AUDAPI", 900, want="result=DONE")
            print("A AUDAPI DONE beacon:", done, flush=True)
            checks.append("result=DONE" in done)
            s1 = b1.serial()
            checks.append(check_open(s1, "a16s", 0))
            m = re.search(r"result=state0_ct=([0-9.]+)_rs=(\d+)_dur=([0-9.]+)_dur-nan=(\w+)_paused=(\w+)_controls=(\w+)_src-ok=(\w+)_vol=([0-9.]+)_muted=(\w+)",
                          "\n".join(beacons("AUDAPI")))
            good = bool(m and float(m.group(1)) >= 0.4 and m.group(2) == "4"
                        and m.group(3) == "4" and m.group(4) == "false"
                        and m.group(5) == "false" and m.group(6) == "true"
                        and m.group(7) == "true" and m.group(8) == "1"
                        and m.group(9) == "false")
            print("A2 state0:", good, m.group(0) if m else "no-state0", flush=True)
            checks.append(good)
            for name, sub in [
                ("A3 ev-pause", "ev-pause"),
                ("A4 pause-ok", "pause-ok"),
                ("A5 ev-play", "ev-play"),
                ("A6 play-ok", "play-ok"),
                ("A7 vol-ok vol=0.5 muted=true", "vol-ok_vol=0.5_muted=true"),
                ("A8 ended-ok ct=4 dur=4 rs=4", "ended-ok_ct=4_dur=4_rs=4_ended=true_n=1"),
                ("A9 listener-ended", "listener-ended_n=1"),
                ("A10 replay-ok", "replay-ok"),
                ("A11 ct0-ok", "ct0-ok"),
                ("A12 seek-err-ok", "seek-err-ok"),
                ("A13 src-ok ct>=0.4 dur=0.5", "src-ok"),
            ]:
                good = beacon_has("AUDAPI", sub)
                print(name, ":", good, flush=True)
                checks.append(good)
            m = re.search(r"result=src-ok_ct=([0-9.]+)_dur=([0-9.]+)", "\n".join(beacons("AUDAPI")))
            good = bool(m and float(m.group(1)) >= 0.4 and m.group(2) == "0.5")
            print("A13b src-ok values:", good, m.group(0) if m else "no-src-ok", flush=True)
            checks.append(good)
            print(f"B1 STK max: {stk_max(s1)}", flush=True)
            for tid, v in stk_max(s1).items():
                results.append(f"b1_stk_{tid}=0x{v:x}")
                checks.append(v < 192 * 1024)
            hc = halt_count(s1)
            print("B1 halt signatures:", hc, flush=True)
            checks.append(hc == 0)
            print("B1 [AUD] error lines:", aud_errors(s1), flush=True)
            checks.append(len(aud_errors(s1)) == 0)
        finally:
            b1.stop()
            snapshot_requests("boot1")

        b2 = Boot("boot2", disk)
        try:
            checks.append(b2.open_browser())
            checks.append(b2.nav(f"{B}/fmt.html"))
            done = wait_beacon("AUDFMT", 900, want="result=DONE")
            print("F AUDFMT DONE beacon:", done, flush=True)
            checks.append("result=DONE" in done)
            s2 = b2.serial()
            for name, sub in [
                ("F1 m16-ok dur=0.5 rs=4", "m16-ok_dur=0.5_rs=4"),
                # o194 run8: a8s is 5512 frames @11025 Hz; the true
                # duration is 5512/11025 = 0.4999546485260771, not the
                # rounded 0.5 the fixture name suggests (F1/F3 divide
                # exactly, which hid this). Product value is correct;
                # frames/rate/sha are pinned exactly by check_open.
                ("F2 s8-ok dur=5512/11025 rs=4", "s8-ok_dur=0.4999546485260771_rs=4"),
                ("F3 m8-ok dur=0.25 rs=4", "m8-ok_dur=0.25_rs=4"),
                ("F4 badfmt-err-ok rs=0", "badfmt-err-ok_rs=0"),
                ("F5 badtrunc-err-ok rs=0", "badtrunc-err-ok_rs=0"),
                ("F6 cap-err-ok rs=0", "cap-err-ok_rs=0"),
            ]:
                good = beacon_has("AUDFMT", sub)
                print(name, ":", good, flush=True)
                checks.append(good)
            opens = aud_opens(s2)
            print("F opens:", opens, flush=True)
            checks.append(check_open(s2, "a16m", 0))
            checks.append(check_open(s2, "a8s", 1))
            checks.append(check_open(s2, "a8m", 2))
            errs = aud_errors(s2)
            print("F errors:", errs, flush=True)
            checks.append(any("wav rc=00000004" in e for _, e in errs))
            checks.append(any("wav rc=00000002" in e for _, e in errs))
            checks.append(any("pcm-cap" in e for _, e in errs))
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

        b3 = Boot("boot3", disk)
        try:
            checks.append(b3.open_browser())
            checks.append(b3.nav(f"{B}/ctl.html"))
            ok = b3.wait_for("[AUD] open idx=00000000", 60)
            print("C [AUD] open seen:", ok, flush=True)
            checks.append(ok)
            checks.append(check_open(b3.serial(), "a8m10", 0))
            cb = wait_beacon("AUDCTL", 120, want="ctl-init")
            print("C ctl-init:", cb, flush=True)
            checks.append("ctl-init_paused=true_controls=true_dur=10" in cb)
            seat_click(b3.mon, *AUD_LINE)
            ok = b3.wait_for("[AUD] resumed", 30)
            print("C1 click resumed seen:", ok, flush=True)
            checks.append(ok)
            cb = wait_beacon("AUDCTL", 60, want="click-play-ok")
            print("C1 click-play-ok:", cb, flush=True)
            checks.append("click-play-ok" in cb)
            seat_click(b3.mon, *AUD_LINE)
            ok = b3.wait_for("[AUD] paused", 30)
            print("C2 click paused seen:", ok, flush=True)
            checks.append(ok)
            cb = wait_beacon("AUDCTL", 60, want="click-pause-ok")
            print("C2 click-pause-ok:", cb, flush=True)
            checks.append("click-pause-ok" in cb)
            s3 = b3.serial()
            m = re.search(r"\[CLICK\] rx=[0-9a-fA-F]+ ry=[0-9a-fA-F]+ li=00000000 best=[0-9a-fA-F]+ tag=audio", s3)
            print("C3 click hit li=0 tag=audio:", bool(m), m.group(0) if m else "", flush=True)
            checks.append(bool(m))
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
