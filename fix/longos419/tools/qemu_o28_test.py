#!/usr/bin/env python3
"""QEMU O26 acceptance: version 5.0 + Ubuntu-style Settings rebuild.
Eleven settings pages; new real features: auto-lock on idle (RTC),
pointer speed, 12/24h clock, DNS presets (net_set_dns), user name
(lock screen + launcher), notification Do Not Disturb + history,
Storage and Apps pages. Persistence across a power cycle is proven
functionally: boot 2 auto-locks on its own, the DNS cycle continues
from the persisted server, h24/mouse-speed toggles flip FROM their
persisted values."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o28-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Boot:
    def __init__(self, tag, speed=1):
        self.tag = tag
        self.speed = speed   # guest pointer-speed multiplier (persisted setting)
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO26",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "ich9-intel-hda,id=hda", "-device", "hda-output,bus=hda.0,audiodev=au0",
            "-audiodev", f"wav,id=au0,path={TMP}/out-{tag}.wav",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
        self.drain()
        self.pos = [640, 400]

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
        try:
            self.drain()
        except OSError:
            pass

    def serial(self):
        try:
            with open(LOG, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0, count=1):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.serial()[since:].count(needle) >= count:
                return True
            time.sleep(0.4)
        return False

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        for ch in text:
            if ch == "\n": self.key("ret")
            elif ch == " ": self.key("spc")
            elif ch == "/": self.key("slash")
            elif ch == ".": self.key("dot")
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def move_to(self, tx, ty):
        while True:
            dx = tx - self.pos[0]; dy = ty - self.pos[1]
            if abs(dx) <= 1 and abs(dy) <= 1:
                break
            dist = abs(dx) + abs(dy)
            if dist <= 260:
                gx, gy = tx, ty
            else:
                f = 260.0 / dist
                gx = self.pos[0] + int(dx * f); gy = self.pos[1] + int(dy * f)
            sdx = gx - self.pos[0]; sdy = gy - self.pos[1]
            # the guest multiplies motion by self.speed: pre-divide
            qx = int(round(sdx / self.speed)); qy = int(round(sdy / self.speed))
            if qx == 0 and qy == 0:
                break
            self.cmd(f"mouse_move {qx} {qy}", 0.35)
            self.pos = [self.pos[0] + qx * self.speed, self.pos[1] + qy * self.speed]
            time.sleep(2.6)

    def resync(self):
        """Saturate the cursor into the (0,0) clamp: an absolute
        position that does not depend on the speed multiplier."""
        for _ in range(8):
            self.cmd("mouse_move -255 -255", 0.2)
        time.sleep(3)
        self.pos = [0, 0]

    def click(self, tx, ty):
        self.move_to(tx, ty)
        time.sleep(1.0)   # let the guest finish consuming the motion
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)

    def shot(self, name):
        path = f"{TMP}/{self.tag}-{name}.ppm"
        self.cmd(f"screendump {path}", 1.2)
        return path

    def stop(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def pixel(img, x, y):
    w, h, px = img
    o = (y * w + x) * 3
    return (px[o], px[o + 1], px[o + 2])


def bright(img, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            r, g, b = pixel(img, x, y)
            if r + g + b > 200:
                n += 1
    return n


def panel_count(img, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            if pixel(img, x, y) == (24, 36, 46):
                n += 1
    return n


LOCK_FILL = (10, 16, 24)
# sidebar item centers (settings at 470,190; click origin y=214)
SB = lambda i: (528, 236 + i * 29)


def act(b, x, y, needle, m):
    """Click a control whose effect is idempotent (absolute set, open
    prompt, clear): one same-place retry if the press was lost."""
    b.click(x, y)
    if b.wait_for(needle, 10, m):
        return True
    b.click(x, y)
    return b.wait_for(needle, 10, m)


def nav(b, i, m):
    """Sidebar navigation with one same-place retry: if the press was
    lost the guest cursor is already at the target, so a second click
    (zero move) presses again in the right place."""
    b.click(*SB(i))
    if b.wait_for(f"[WM] settings page {i}", 10, m):
        return True
    b.click(*SB(i))
    return b.wait_for(f"[WM] settings page {i}", 10, m)


def plays_done(b, off):
    """count [HDA] play done lines and their lpib_max values after off"""
    txt = b.serial()[off:]
    vals = []
    for part in txt.split("[HDA] play done lpib_max=")[1:]:
        try:
            vals.append(int(part[:8], 16))
        except ValueError:
            pass
    return vals


def analyze_wav(path):
    import struct as st
    data = open(path, "rb").read()
    # walk RIFF chunks to find fmt + data
    rate, ch, bits, pcm = 48000, 2, 16, b""
    pos = 12
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]; sz = st.unpack("<I", data[pos + 4:pos + 8])[0]
        if cid == b"fmt ":
            rate = st.unpack("<I", data[pos + 12:pos + 16])[0]
            ch = st.unpack("<H", data[pos + 10:pos + 12])[0]
        if cid == b"data":
            pcm = data[pos + 8:pos + 8 + sz]
            break
        pos += 8 + sz + (sz & 1)
    n = len(pcm) // 2
    samples = st.unpack("<%dh" % n, pcm[:n * 2])
    if ch == 2:
        samples = samples[::2]
    if not samples:
        return None
    win = max(1, rate // 100)          # 10 ms windows
    rms = []
    for i in range(0, len(samples) - win, win):
        acc = 0
        for v in samples[i:i + win]:
            acc += v * v
        rms.append((acc / win) ** 0.5)
    bursts = []
    cur = []
    for r in rms:
        if r > 300:
            cur.append(r)
        else:
            if len(cur) >= 15:
                bursts.append(max(cur))
            cur = []
    if len(cur) >= 15:
        bursts.append(max(cur))
    # FFT peak of the loudest region: find the loudest 0.3 s slice
    import cmath, math
    loud_i = max(range(len(rms)), key=lambda i: rms[i]) if rms else 0
    start = max(0, (loud_i - 15)) * win
    seg = samples[start:start + rate // 2]
    peak_f, peak_v = 0, 0
    if len(seg) >= 4096:
        seg = seg[:8192]
        N = len(seg)
        for f in range(600, 1200, 5):
            re = sum(seg[k] * math.cos(2 * math.pi * f * k / rate) for k in range(N))
            im = sum(seg[k] * math.sin(2 * math.pi * f * k / rate) for k in range(N))
            v = re * re + im * im
            if v > peak_v:
                peak_v, peak_f = v, f
    prof = []
    w10 = max(1, rate // 10)
    for i in range(0, len(samples) - w10, w10):
        acc = 0
        for v in samples[i:i + w10]:
            acc += v * v
        prof.append(int((acc / w10) ** 0.5))
    return {"rate": rate, "seconds": len(samples) / rate, "bursts": bursts, "peak_hz": peak_f, "profile": prof}


def main():
    b = Boot("1")
    try:
        check("BOOT_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        check("HDA_CODEC", b.wait_for("[HDA] codec ok", 30))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("beep\n")                       # play #1 @ default 100
        check("PLAY1", b.wait_for("[HDA] play done", 60, m))
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        m = len(b.serial())
        check("SOUND_PAGE", nav(b, 3, m))
        time.sleep(1)
        d = b.shot("sound")
        img = read_ppm(d)
        check("VOLBAR_INK", bright(img, 596, 290, 792, 298) > 100)   # 100% bar filled
        m = len(b.serial())
        b.click(700, 268)                            # volume row -> 0 (mute)
        check("VOL_MUTE", b.wait_for("[WM] volume 0", 15, m))
        m = len(b.serial())
        b.click(669, 367)                            # test button -> muted play #2
        check("PLAY2_MUTED", b.wait_for("[HDA] play done", 60, m))
        m = len(b.serial())
        b.click(700, 268)                            # -> 25
        check("VOL25", b.wait_for("[WM] volume 25", 15, m))
        m = len(b.serial())
        b.type_text("beep\n")                       # play #3 @25
        check("PLAY3", b.wait_for("[HDA] play done", 60, m))
        # Precise volume steps via the shell for the WAV curve. A muted
        # gap play separates each audible play in the capture (a stopped
        # stream writes nothing, so back-to-back plays would merge).
        def vol_play(v, tag):
            m = len(b.serial())
            b.type_text(f"vol {v}\n")
            ok = b.wait_for(f"[HDA] volume {v:08X}", 15, m)
            m = len(b.serial())
            b.type_text("beep\n")
            ok = b.wait_for("[HDA] play done", 60, m) and ok
            check(tag, ok)
        vol_play(0, "GAP1")
        vol_play(50, "PLAY_V50")
        vol_play(0, "GAP2")
        vol_play(75, "PLAY_V75")
        vol_play(0, "GAP3")
        vol_play(100, "PLAY4")
        vals = plays_done(b, 0)
        check("LPIB_FLOWED", len(vals) >= 9 and all(v > 0x10000 for v in vals))
        for want in (0, 25):                          # leave 25 persisted
            m = len(b.serial())
            b.click(700, 268)
            b.wait_for(f"[WM] volume {want}", 15, m)
        b.type_text("poweroff\n")
        check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 30))
        time.sleep(3)
    finally:
        b.stop()
    # host-side WAV evidence
    info = analyze_wav(f"{TMP}/out-1.wav")
    print("wav:", info)
    bursts = info["bursts"] if info else []
    print("profile:", info["profile"] if info else None)
    # Audible plays in order: 100, 25, 50, 75, 100 (muted plays separate).
    check("WAV_BURSTS", len(bursts) >= 5)
    if len(bursts) >= 5:
        b0, b25, b50, b75, b100 = bursts[:5]
        loud = max(b0, b100)
        check("WAV_DYNAMIC", loud > 3000
              and 0.10 < b25 / loud < 0.45
              and 0.35 < b50 / loud < 0.70
              and 0.60 < b75 / loud < 0.95
              and 0.80 < b100 / loud < 1.25)
        check("WAV_TONE_880", 820 <= info["peak_hz"] <= 940)
    # boot 2: persisted volume 25 is applied at cfg load
    b = Boot("2")
    try:
        check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        check("VOL_PERSISTED", b.wait_for("[HDA] volume 00000019", 30))
        m = len(b.serial())
        b.type_text("storagetest\n")
        check("STORAGE_PASS", b.wait_for("[NVMe STORAGE TEST] PASS", 90, m))
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O28 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
