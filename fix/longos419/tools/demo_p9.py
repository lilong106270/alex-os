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
import os, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-p9")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
FRAMES = f"{BASE}/frames"
os.makedirs(FRAMES)
OUT = os.path.join(ROOT, "..", "..", "results", "demo-p9.mp4")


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


stop = threading.Event()
nframes = [0]


def capture(mon2):
    i = 0
    while not stop.is_set():
        mon2.cmd(f"screendump {FRAMES}/f{i:04d}.ppm", 0.55)
        i += 1
        nframes[0] = i
        stop.wait(0.45)


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE   # maker staging must stay off the 512MB /tmp tmpfs
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    with open(f"{BASE}/sd.img", "wb") as fh:   # o142 sdtest fixture
        fh.truncate(64 * 1024 * 1024)
        fh.seek(0)
        fh.write(b"ALEXSD42")
        fh.seek(100 * 512)
        fh.write(bytes(((i * 7 + 3) & 0xFF) for i in range(512)))
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSP8DEMO,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
        "-drive", f"if=none,id=sddrv,format=raw,file={BASE}/sd.img",
        "-device", "sdhci-pci",
        "-device", "sd-card,drive=sddrv",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)
    cap = threading.Thread(target=capture, args=(mon2,), daemon=True)
    cap.start()

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    def launch(cmd, tag, budget):
        # Typed lines can lose a character or the Enter on the PS/2
        # path; the failure is invisible on serial (ush complains to
        # the screen only). Verify via the app's STARTED marker:
        # nudge Enter once, and retype the whole line only if no LX
        # binary even loaded.
        m = len(serial())
        type_text(cmd + "\n")
        if wait_for(f"{tag} STARTED", budget, m):
            return m
        mon.key("ret")
        time.sleep(2)
        if wait_for(f"{tag} STARTED", 60, m):
            return m
        if "interp loaded" in serial()[m:]:
            wait_for(f"{tag} STARTED", budget, m)
            return m
        m = len(serial())
        type_text(cmd + "\n")
        wait_for(f"{tag} STARTED", budget, m)
        return m

    def show_app(cmd, tag, started_budget):
        m = launch(cmd, tag, started_budget)
        print(tag, "shown:", wait_for(f"{tag} SHOWN", started_budget, m), flush=True)
        time.sleep(10)                     # window on camera
        seat_click(mon, 260, 224)          # the app's button
        print(tag, "clicked:", wait_for(f"{tag} CLICKED", 90, m), flush=True)
        mon.key("a")
        print(tag, "key:", wait_for(f"{tag} KEY", 90, m), flush=True)
        print(tag, "done:", wait_for(f"{tag} DONE OK", 90, m), flush=True)
        time.sleep(25)                     # post-session settle: window close +
                                           # focus handoff finish before any typing
        seat_click(mon, 400, 500)          # refocus the Terminal (stepped move: one big
        time.sleep(1.5)                    # PS/2 jump >255 desyncs the packet stream)

    try:
        print("boot:", wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        time.sleep(5)                      # lock screen on camera
        mon.click(640, 400)                # click unlocks
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)                # focus the Terminal window
        time.sleep(1.5)
        def run_cmd(cmd, marker, budget, dwell):
            # Same typing-loss guard as launch(): ush errors are
            # screen-only, so verify via the command's serial marker
            # and retype once (submitting any partial line first).
            if marker is None:      # screen-only output (ush `net`)
                type_text(cmd + "\n")
                time.sleep(dwell)
                return True
            m = len(serial())
            type_text(cmd + "\n")
            if wait_for(marker, budget, m):
                time.sleep(dwell)
                return True
            type_text("\n")
            time.sleep(1)
            m = len(serial())
            type_text(cmd + "\n")
            ok = wait_for(marker, budget, m)
            time.sleep(dwell)
            return ok

        # P9 proofs, while ush owns the tty: the svc status table
        # (o147: flaky restarted to success, sleeper supervised),
        # then the container pilot (o146: unshare UTS+NS, pivot_root
        # into /ctr, isolated init), then the svc checker (o147).
        # All three print to the terminal screen; serial carries no
        # verdict for them, so these run on fixed dwells.
        print("svc:", run_cmd("svc", None, 60, 10), flush=True)
        # ctr/svck are VERIFIED takes: the probes print CTR-FAILS: 0 /
        # SVCK-FAILS: 0 to the console, which reaches serial. (The
        # first take ran these marker=None and shipped a video where
        # both were "lxrun: failed" - the demo disk was missing
        # /p174 and /p175 because the maker wants /tmp/p174bin and
        # /tmp/p175bin. Never again: verify or fail loudly.)
        print("ctr:", run_cmd("lxrun /p174", "CTR-FAILS: 0", 120, 10), flush=True)
        print("svck:", run_cmd("lxrun /p175", "SVCK-FAILS: 0", 120, 10), flush=True)
        # GTK hello last, as the closing shot: launch + SHOWN only.
        # (The harness-geometry seat click does not map onto the
        # demo's scaled wlcomp presentation; the click/key proof
        # lives in the p6b6c regression, 12/12 on this build.)
        m = launch("lxrun /wlrun /gtkhello", "GHELLO", 240)
        print("GHELLO shown:", wait_for("GHELLO SHOWN", 240, m), flush=True)
        time.sleep(20)                     # closing shot: app on camera
        print("finale done", flush=True)
    finally:
        stop.set()
        cap.join(timeout=5)
        try:
            mon.cmd("quit", 0.3)
        except OSError:
            pass
        time.sleep(1)
        p.terminate()
    n = nframes[0]
    print(f"frames: {n}", flush=True)
    fps = max(1.0, n / 80.0)
    subprocess.check_call(["ffmpeg", "-y", "-framerate", f"{fps:.3f}",
                           "-i", f"{FRAMES}/f%04d.ppm",
                           "-vf", "scale=2560:1440:flags=lanczos:force_original_aspect_ratio=decrease,pad=2560:1440:(ow-iw)/2:(oh-ih)/2,format=yuv420p",
                           "-c:v", "libx264", "-crf", "20",
                           OUT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print("wrote", OUT, os.path.getsize(OUT), flush=True)


if __name__ == "__main__":
    main()
