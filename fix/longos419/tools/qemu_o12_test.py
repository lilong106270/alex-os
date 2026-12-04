#!/usr/bin/env python3
"""QEMU O12 acceptance (stage A): CJK display. The kernel shell 'cn'
command writes a Chinese sample file; the editor opens it; the Help
window carries Chinese lines. Screenshots are checked for dense
16-px glyph ink in the text areas (CJK cells are far denser than
ASCII), and the PNGs are kept for eyeball review."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o12-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
LOG = f"{TMP}/serial.log"
SOCK = f"{TMP}/mon.sock"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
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
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        self.drain()

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)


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


def key_of(ch):
    if ch == "\n": return "ret"
    if ch == " ": return "spc"
    if ch == "/": return "slash"
    if ch == ".": return "dot"
    if ch.isupper(): return "shift-" + ch.lower()
    return ch


def type_text(mon, text):
    for ch in text:
        mon.key(key_of(ch))


def ink_in_region(ppm_path, x0, y0, x1, y1, bg=(16, 24, 32)):
    """Non-background pixel count in a PPM region: CJK glyph cells
    carry far more ink than the same area of blank window."""
    with open(ppm_path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w = int(parts[1].split()[0])
    body = parts[3]
    n = 0
    for yy in range(y0, y1):
        base = yy * w * 3
        for xx in range(x0, x1):
            o = base + xx * 3
            if (body[o], body[o + 1], body[o + 2]) != bg:
                n += 1
    return n


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO12",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)
    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 120))
        time.sleep(2)
        # Help first: once the editor opens it owns the keyboard, so
        # shell commands must go before it (or after closing it).
        type_text(mon, "gui help\n")
        time.sleep(2)
        mon.cmd(f"screendump {TMP}/help.ppm", 1.2)
        hink = ink_in_region(f"{TMP}/help.ppm", 314, 370, 900, 445)
        check("HELP_CJK_INK", hink > 800)
        m = len(serial())
        type_text(mon, "cn\n")
        check("CN_WRITTEN", wait_for("[CN] sample written", 15, m))
        m = len(serial())
        type_text(mon, "edit /CN.TXT\n")
        check("EDITOR_OPEN", wait_for("[EDIT] open /CN.TXT", 20, m))
        time.sleep(2)
        mon.cmd(f"screendump {TMP}/editor.ppm", 1.2)
        # Editor window at (240,90); text starts (254,150). The first
        # content line "LongOS " + 4 CJK chars occupies y 150..166,
        # x 254..254+7*8+4*16=374. Dense CJK ink => thousands of
        # non-bg pixels in the CJK half (x 310..374).
        ink = ink_in_region(f"{TMP}/editor.ppm", 310, 150, 374, 166)
        check("EDITOR_CJK_INK", ink > 150)
        print(f"artifacts: {TMP} (editor ink {ink}, help ink {hink})")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    ok = all(checks)
    print(f"QEMU O12 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
