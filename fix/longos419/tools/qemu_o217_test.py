#!/usr/bin/env python3
"""o217: WebSocket remainder -- binary ArrayBuffer/Blob pass-through,
subprotocol negotiation, permessage-deflate (o209 inflate reuse),
P-256 TLS 1.2 wss, 4-way parallel wss handshake timing, single wss
handshake timing + Origin regression + 70 KiB ACK regression.
Single boot (fresh disk): A1 ws binary 200 KiB (arraybuffer + blob
+ send(Blob) 64 KiB + 256 B all-values), A2 subprotocol (chat /
[foo,chat] / mismatch->1006 / no-offer->'' / no-arg->''), A3 deflate
(200 KiB text + 200 KiB binary, fragmented deflate, context takeover
2x64 KiB, unknown extension -> 1006, bad param -> 1006), A4 4x wss
parallel + 5th ctor throw + open-time spread, A5 P-256 wss 1.2
handshake + text + 200 KiB binary + close, A6 single wss handshake
timing + Origin (server log) + 70 KiB ACK regression.
Also reports [STK] hwm max and halt-signature count. Verdict: RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o217-run5-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o217-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"cpu_index-miss", r"\[FAULT\]", r"halting"]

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
             "-device", "nvme,serial=LONGOSO217,id=nv0",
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

    def nav(self, url, budget=90):
        m = len(self.serial())
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        import urllib.parse
        path = urllib.parse.urlparse(url).path
        got = path in requests_log()
        for _ in range(3):
            if got:
                break
            time.sleep(5)
            got = path in requests_log()
        print(f"{self.name} nav {path}: loaded={ok} fetched={got}", flush=True)
        return ok and got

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


def beacons(test):
    return [l for l in requests_log().splitlines()
            if l.startswith("BEACON") and f"test={test} " in l]


def wait_beacon(test, timeout=90):
    t0 = time.time()
    n0 = len(beacons(test))
    while time.time() - t0 < timeout:
        b = beacons(test)
        if len(b) > n0:
            return b[-1]
        time.sleep(0.5)
    return beacons(test)[-1] if beacons(test) else "none"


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


def a4_timing(log):
    """Server-side per-connection timing for the 4x wss burst on 21701:
    returns (tls_ms list, hs_ok spread seconds) for the 4 /echo 101s."""
    hs_times = []
    for line in log.splitlines():
        if "WS-HS-OK /echo port=21701" in line:
            m = re.search(r"@(\d+\.\d+)$", line)
            if m:
                hs_times.append(float(m.group(1)))
    tls_ms = []
    for line in log.splitlines():
        if "WS-TCP-CONN" in line and "srvport=21701" in line:
            m = re.search(r"accept_ms=(\d+)", line)
            if m:
                tls_ms.append(int(m.group(1)))
    return hs_times, tls_ms


def main():
    checks = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL)
    time.sleep(1)
    # preflight: all four listeners must answer before the guest boots
    for url, name in [("http://127.0.0.1:21700/notws", "21700 plain"),
                      ("https://127.0.0.1:21701/notws", "21701 wss 1.3"),
                      ("https://127.0.0.1:21704/notws", "21704 wss 1.2 RSA"),
                      ("https://127.0.0.1:21705/notws", "21705 wss 1.2 P-256")]:
        args = ["curl", "-sk", "-m", "5", url]
        if "21704" in url or "21705" in url:
            args = ["curl", "-sk", "-m", "5", "--tlsv1.2", "--tls-max", "1.2", url]
        pre = subprocess.run(args, capture_output=True, text=True)
        print(f"site preflight {name}:", pre.stdout.strip()[:40], flush=True)
        if "plain http" not in pre.stdout:
            raise SystemExit(f"site preflight {name} failed")
    probe = subprocess.run(["python3", os.path.join(SITE, "probe.py")],
                           capture_output=True, text=True)
    print(probe.stdout, flush=True)
    checks.append(probe.returncode == 0)
    W = "http://10.0.2.2:21700"
    S = "https://10.0.2.2:21701"
    S5 = "https://10.0.2.2:21705"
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
            # A1 binary ArrayBuffer/Blob 200 KiB
            checks.append(b1.nav(f"{W}/a1.html"))
            a1 = wait_beacon("a1", 600)
            print("A1 beacon:", a1, flush=True)
            checks.append("b1=ok" in a1 and "b2=ok" in a1)
            checks.append("b3=ok" in a1 and "b4=ok" in a1)
            checks.append("close=1000_clean=true" in a1 and "rs=3" in a1)
            # A2 subprotocol negotiation
            checks.append(b1.nav(f"{W}/a2.html"))
            a2 = wait_beacon("a2", 300)
            print("A2 beacon:", a2, flush=True)
            checks.append("s1=ok" in a2 and "s2=ok" in a2)
            checks.append("s3=ok" in a2)
            checks.append("s4=ok" in a2 and "s5=ok" in a2)
            # A3 permessage-deflate
            checks.append(b1.nav(f"{W}/a3.html"))
            a3 = wait_beacon("a3", 300)
            print("A3 beacon:", a3, flush=True)
            checks.append("d1=ok" in a3 and "d1b=ok" in a3)
            checks.append("d2=ok" in a3)
            checks.append("d3a=ok" in a3 and "d3b=ok" in a3)
            checks.append("d4=ok" in a3 and "d5=ok" in a3)
            # A4 4x parallel wss handshake + timing
            checks.append(b1.nav(f"{S}/a4.html"))
            a4 = wait_beacon("a4", 120)
            print("A4 beacon:", a4, flush=True)
            checks.append("open=4" in a4 and "throw=yes" in a4)
            m = re.search(r"dt=(\d+(?:-\d+){3})", a4)
            if m:
                dts = [int(x) for x in m.group(1).split("-")]
                spread = max(dts) - min(dts)
                print(f"A4 client-side open spread: {spread} ms (dt={dts})", flush=True)
                checks.append(spread <= 15000)
            else:
                print("A4: no dt in beacon", flush=True)
                checks.append(False)
            log = requests_log()
            hs_times, tls_ms = a4_timing(log)
            print(f"A4 server-side HS-OK times (21701 /echo): {hs_times[-4:]}", flush=True)
            print(f"A4 server-side TLS accept_ms (21701): {tls_ms[-4:]}", flush=True)
            # A5 P-256 wss 1.2
            checks.append(b1.nav(f"{S5}/a5.html"))
            a5 = wait_beacon("a5", 300)
            print("A5 beacon:", a5, flush=True)
            checks.append("open=yes" in a5 and "text=ok" in a5
                          and "bin=ok" in a5 and "close=1000_clean=true" in a5
                          and "rs=3" in a5)
            m5 = re.search(r"hs=(\d+)", a5)
            print("A5 single wss handshake ms:", m5.group(1) if m5 else "?", flush=True)
            checks.append(bool(m5) and int(m5.group(1)) < 60000)
            # A6 single wss handshake timing + Origin + 70 KiB ACK regression
            checks.append(b1.nav(f"{S}/a6.html"))
            a6 = wait_beacon("a6", 300)
            print("A6 beacon:", a6, flush=True)
            m6 = re.search(r"len=(\d+)_sum=(\d+)_ticks=(\d+)_rs=(\d+)", a6)
            checks.append("open=yes" in a6 and bool(m6) and m6.group(1) == "70000"
                          and m6.group(2) == str(70000 * 65)
                          and "close=1000_clean=true" in a6)
            mhs = re.search(r"hs=(\d+)", a6)
            print("A6 single wss handshake ms:", mhs.group(1) if mhs else "?", flush=True)
            checks.append(bool(mhs))
            log = requests_log()
            print("server Origin a6:", "origin=https://10.0.2.2:21701" in log, flush=True)
            checks.append("origin=https://10.0.2.2:21701" in log)
            s1 = b1.serial()
            print(f"B1 STK max: 0x{stk_max(s1):x}", flush=True)
            hc = halt_count(s1)
            print("halt signatures:", hc, flush=True)
            checks.append(hc == 0)
            # server-side deflate negotiation evidence
            print("server deflate noctx:", "ext_sel=permessage-deflate; server_no_context_takeover; client_no_context_takeover" in log, flush=True)
            checks.append("ext_sel=permessage-deflate; server_no_context_takeover; client_no_context_takeover" in log)
            # server-side close handshake evidence
            print("server CLOSE-1000:", "WS-CLOSE /echo code=1000" in log, flush=True)
            checks.append("WS-CLOSE /echo code=1000" in log)
        finally:
            b1.stop()

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
        with open(os.path.join(BASE, "RESULT.txt"), "w") as _rf:
            _rf.write(f"RESULT: {sum(checks)}/{len(checks)} PASS\n")
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
