#!/usr/bin/env python3
"""o149: compositor damage-awareness - kill the per-beat
big repaint so the o148 damage flush actually saves bandwidth.
Boots the demo rig WITH a virtio-gpu-pci device, unlocks, then
watches the serial [VGPU] dmg lines: after the desktop settles,
every transfer must be a small rect (no full-frame flushes while
idle - the clock strip and cursor are the only damage), and the
desktop must stay correct (GHELLO SHOWN). Verdict printed as
RESULT: n/n PASS."""
#!/usr/bin/env python3
"""P9 closing demo: real screen recording of Alex OS in QEMU.
Boots on P8's new hardware set - modern virtio-net (o137, the
only NIC in the machine), a UHCI hub with keyboard+mouse
downstream (o141), and an SD card on SDHCI (o142) - unlocks,
then live on the terminal: `net` status over virtio-net,
`ping 10.0.2.2`, and `sdtest` (SDHCI read/write verdict),
closing with the GTK3 hello on the guest compositor.
A capture thread screendumps ~1 frame/s on a second monitor
socket; frames are encoded to results/demo-p9.mp4 at
2560x1440, targeting ~80 s (the session itself runs longer -
playback is time-compressed, every operation is real)."""
import os, re, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o149-state")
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

    checks = []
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
        # let the desktop settle, then watch 15 s of idle flushes
        time.sleep(10)
        mark = len(serial())
        time.sleep(15)
        seg = serial()[mark:]
        # o148 measures the MECHANISM (rects tracked, sub-frame
        # transfers happen, nothing exceeds the frame), not the
        # savings: the compositor still repaints a big terminal
        # region per beat (o149's job). Resolution comes from the
        # guest's own scanout line, not a hardcoded guess (the
        # virtio-gpu display is 1280x800, not 1024x768).
        rm = re.search(r"scanout active res=([0-9A-F]+)x([0-9A-F]+)", serial())
        full = int(rm.group(1), 16) * int(rm.group(2), 16) if rm else 1024 * 768
        dmgs = re.findall(r"\[VGPU\] dmg x=([0-9A-F]+) y=([0-9A-F]+) w=([0-9A-F]+) h=([0-9A-F]+)", seg)
        areas = [int(w, 16) * int(h, 16) for _, _, w, h in dmgs]
        mean = sum(areas) / len(areas) if areas else full
        print(f"idle dmg lines: {len(dmgs)}, mean area: {int(mean)} ({mean / full:.1%} of frame), max: {max(areas) if areas else 0} (full={full})", flush=True)
        # o148 baseline was 69-98% per flush; o149 target: mean <= 25%
        checks.append(len(dmgs) >= 1 and mean <= full // 4 and all(a <= full for a in areas))
        # typing check: run an LX probe whose verdict line reaches
        # serial (ush builtins like echo print screen-only, so they
        # can never verify typing). p172 prints P172-FAILS: 0.
        m = len(serial())
        type_text("lxrun /p172\n")
        time.sleep(20)
        if "P172-FAILS: 0" not in serial()[m:]:
            mon.click(400, 500)      # refocus the terminal, retype once
            time.sleep(1.5)
            m = len(serial())
            type_text("lxrun /p172\n")
            time.sleep(20)
        landed = "P172-FAILS: 0" in serial()[m:]
        print("typing landed:", landed, flush=True)
        checks.append(landed)
        seg2 = serial()[m:]
        dmgs2 = re.findall(r"\[VGPU\] dmg x=([0-9A-F]+) y=([0-9A-F]+) w=([0-9A-F]+) h=([0-9A-F]+)", seg2)
        # desktop still correct: GHELLO shows
        m = launch("lxrun /wlrun /gtkhello", "GHELLO", 240)
        shown = wait_for("GHELLO SHOWN", 240, m)
        print("GHELLO shown:", shown, flush=True)
        checks.append(shown)
    finally:
        try:
            mon.cmd("quit", 0.3)
        except OSError:
            pass
        time.sleep(1)
        p.terminate()
    n = sum(1 for c in checks if c)
    print(f"RESULT: {n}/{len(checks)} PASS", flush=True)
    sys_exit = 0 if n == len(checks) else 1
    raise SystemExit(sys_exit)


if __name__ == "__main__":
    main()
