#!/usr/bin/env python3
"""o150: native browser capability audit (P10 queue item 2).
Boots the demo rig WITH virtio-gpu, opens the native browser, and drives
it through a local test site on the host (10.0.0.2:18099 - slirp gateway).
Each capability test page beacons its verdict back by navigating to
/beacon (JS location assignment works through the script-nav path), so
the harness scores from the host server log. This is an AUDIT: a missing
capability is a finding, not a failure - a check passes when the test
produced decisive evidence either way. Verdict printed as RESULT: n/n."""
import os, re, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o151-hang-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"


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

    def query(self, c, timeout=12):
        self.drain()
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return ""
        import re as _re2
        buf = b""
        self.s.settimeout(0.4)
        t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                d = self.s.recv(65536)
            except OSError:
                d = b""
            if d:
                buf += d
                if buf.rstrip().endswith(b"(qemu)"):
                    break
        txt = buf.decode("utf-8", errors="replace")
        txt = _re2.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", txt)
        return txt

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
        time.sleep(1.4)                    # let the pointer settle (o18 lesson)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial()[since:]:
            return True
        time.sleep(0.4)
    return False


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


def seat_move(mon, x, y, settle=2.5):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(settle)


def seat_click(mon, x, y):
    seat_move(mon, x, y, 2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)   # hold: guarantees a seat round samples the press
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)



def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO148,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-gpu-pci",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)

    def shot(name):
        mon2.cmd(f"screendump {BASE}/{name}.ppm", 0.6)
        try:
            with open(f"{BASE}/{name}.ppm", "rb") as fh:
                data = fh.read()
            return data
        except OSError:
            return b""

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    def launch(cmd, tag, budget):
        m = len(serial())
        type_text(cmd + "\n")
        if wait_for(f"{tag} STARTED", budget, m):
            return m
        mon.key("ret")
        time.sleep(2)
        if wait_for(f"{tag} STARTED", 60, m):
            return m
        m = len(serial())
        type_text(cmd + "\n")
        wait_for(f"{tag} STARTED", budget, m)
        return m

    server = subprocess.Popen(["python3", os.path.expanduser("~/workspace/.scratch-o61/o150-site/server.py")],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    checks = []
    results = {}
    def beacons():
        try:
            return open(os.path.expanduser("~/workspace/.scratch-o61/o150-site/requests.log")).read()
        except OSError:
            return ""
    def nav(url, budget=40):
        m = len(serial())
        seat_click(mon, 300, 85)          # address bar (window 110,46; bar ry 4..28, rx>=100)
        time.sleep(0.5)
        type_text(url + "\n")
        ok = wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)                     # let JS timers/beacons fire
        return ok
    def beacon_result(test):
        for line in beacons().splitlines():
            if line.startswith("BEACON") and f"test={test} " in line:
                return line.split("result=", 1)[1]
        return None
    try:
        ok = wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        print("browser open:", wait_for("[BROWSE] open", 30), flush=True)
        time.sleep(2)
        B = "http://10.0.2.2:18099"
        # ls.html's inline script throws ReferenceError (localStorage missing)
        # and the catch navigates to a beacon. Load it 5x: if the throw path
        # is the trigger, one of the loads should #GP.
        import re as _re
        def dump_state(tag):
            print("=== DUMP", tag, "===", flush=True)
            path = os.path.expanduser(f"~/workspace/longos-419/results/o151-hangdump-{tag}.txt")
            with open(path, "w") as fh:
                fh.write(mon2.query("info status"))
                for cpu in range(4):
                    mon2.query(f"cpu {cpu}")
                    out = mon2.query("info registers")
                    fh.write(f"\n=== cpu{cpu} registers ===\n" + out)
                    mr = _re.search(r"RIP=([0-9a-f]{16})", out)
                    ms = _re.search(r"RSP=([0-9a-f]{16})", out)
                    print(f"cpu{cpu} RIP={mr.group(1) if mr else '?'} RSP={ms.group(1) if ms else '?'}", flush=True)
                    if ms:
                        stk = mon2.query(f"x/80gx 0x{ms.group(1)}")
                        fh.write(f"\n=== cpu{cpu} stack rsp=0x{ms.group(1)} ===\n" + stk)
            print("dump saved:", path, flush=True)
        loads_ok = 0
        for p in ["vK","dom","vI"]*6:
            m0 = len(serial())
            r = nav(f"{B}/{p}.html", budget=60)
            print(f"variant {p}: loaded={r}", flush=True)
            if r: loads_ok += 1
            seg = serial()[m0:]
            if "[FAULT] kernel fault" in serial():
                print("FAULTED", flush=True)
                dump_state("fault")
                break
            if not r and "[L151] ev" in seg and "JS_Eval-done" not in seg:
                time.sleep(15)
                seg = serial()[m0:]
                if "JS_Eval-done" not in seg and "[BROWSE] loaded" not in seg:
                    print("HANG CONFIRMED - sampling wedged CPU", flush=True)
                    for k in range(3):
                        dump_state(f"sample{k}")
                        time.sleep(3)
                    break
                else:
                    print("recovered during confirm window", flush=True)
            time.sleep(2)
        else:
            print("no fault/hang in any variant", flush=True)
        # o152: honest verdict -- the old RESULT only counted the boot check,
        # so a machine halted by [SFRAME] still reported 1/1 PASS (run16).
        s = serial()
        checks.append("[SFRAME] halting" not in s)
        checks.append("[FAULT] kernel fault" not in s)
        checks.append(loads_ok == 18)
        print(f"loads_ok={loads_ok}/18 sframe_halt={'[SFRAME] halting' in s} faulted={'[FAULT] kernel fault' in s}", flush=True)
        anc = _re.search(r"\[L151\] begin anchor=([0-9A-Fa-f]+) eval=([0-9A-Fa-f]+) shimfree=([0-9A-Fa-f]+)", serial())
        print("ANCHOR:", anc.groups() if anc else None, flush=True)
        print("faulted:", "[FAULT] kernel fault" in serial(), flush=True)
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()
        try:
            p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            p.kill()
        except Exception:
            pass


if __name__ == "__main__":
    main()
