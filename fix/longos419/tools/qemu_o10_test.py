#!/usr/bin/env python3
"""QEMU O10 acceptance: editor redo (Ctrl+Y / Ctrl+Shift+Z) with the
classic new-edit-invalidates-redo rule, and find-match highlighting
(the painted span is verified by screenshot pixels). Boot 1 edits
and saves; boot 2 reuses the same data disk and verifies the saved
content from ush. Scaffolding mirrors qemu_o9_test.py."""
import os, shutil, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOGDIR = os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp")
TMP = tempfile.mkdtemp(prefix="longos419-o10-", dir=LOGDIR)
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"],
                      stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"],
                      stdout=subprocess.DEVNULL)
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


SHIFTED = {">": "dot", "!": "1", "_": "minus"}


def key_of(ch):
    if ch == "\n": return "ret"
    if ch == " ": return "spc"
    if ch == "-": return "minus"
    if ch == "/": return "slash"
    if ch == ".": return "dot"
    if ch in SHIFTED: return "shift-" + SHIFTED[ch]
    if ch.isupper(): return "shift-" + ch.lower()
    return ch


def type_text(mon, text):
    for ch in text:
        mon.key(key_of(ch))


def launch():
    if os.path.exists(LOG):
        os.remove(LOG)
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO10",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    return p, Mon(SOCK)


def stop(p):
    p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()


def hlbg_pixels(ppm_path, x0, y0, x1, y1):
    """Count amber highlight pixels (200,160,24) in a PPM region."""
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
            if body[o] == 200 and body[o + 1] == 160 and body[o + 2] == 24:
                n += 1
    return n


def boot_ready():
    if not wait_for("[SCHED] preemptive", 120):
        return False
    time.sleep(2)
    return True


def main():
    # ---------- boot 1: editor work ----------
    p, mon = launch()
    try:
        check("BOOT_READY", boot_ready())
        type_text(mon, "mkbin\n"); time.sleep(1.5)
        type_text(mon, "ush\n")
        check("USH", wait_for("ush: ring-3 shell", 25))
        time.sleep(1)
        type_text(mon, "echo one two one > /ED.TXT\n")
        time.sleep(2.5)
        type_text(mon, "exit\n"); time.sleep(2)
        m = len(serial())
        type_text(mon, "edit /ED.TXT\n")
        check("EDITOR_OPEN", wait_for("[EDIT] open /ED.TXT", 20, m))
        time.sleep(1.5)
        # click into the text area: pointer boots at (640,400) -> (260,155)
        mon.cmd("mouse_move -380 -245", 0.4)
        time.sleep(0.6)
        mon.cmd("mouse_button 1", 0.3); time.sleep(0.5); mon.cmd("mouse_button 0", 0.3)
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/base.ppm", 1.2)
        base = hlbg_pixels(f"{TMP}/base.ppm", 318, 150, 342, 166)
        check("HL_NONE_BEFORE", base < 10)
        # Ctrl+F "one" Enter -> hit at byte 8, highlight painted
        m = len(serial())
        mon.key("ctrl-f"); time.sleep(0.8)
        type_text(mon, "one")
        mon.key("ret"); time.sleep(1.5)
        check("FIND_HIT1", wait_for("[EDIT] find pos=00000008", 10, m))
        # F3 wraps to byte 0; then wiggle the cursor (state-neutral)
        # to force repaints before screenshotting the highlight.
        m = len(serial())
        mon.key("f3"); time.sleep(1.2)
        check("FIND_HIT2_WRAP", wait_for("[EDIT] find pos=00000000", 10, m))
        mon.key("right"); time.sleep(0.6)
        mon.key("left"); time.sleep(0.6)
        mon.cmd(f"screendump {TMP}/hl.ppm", 1.2)
        hl = hlbg_pixels(f"{TMP}/hl.ppm", 254, 150, 278, 166)
        check("HIGHLIGHT_ON", hl > 100)
        # insert X at 0, undo, redo
        type_text(mon, "X"); time.sleep(1)
        m = len(serial())
        mon.key("ctrl-z"); time.sleep(1)
        check("UNDO", wait_for("[EDIT] undo", 10, m))
        m = len(serial())
        mon.key("ctrl-y"); time.sleep(1)
        check("REDO", wait_for("[EDIT] redo", 10, m))
        # Q edit, undo (redo armed), W edit (redo invalidated), Ctrl+Y must not redo
        type_text(mon, "Q"); time.sleep(1)
        mon.key("ctrl-z"); time.sleep(1)
        type_text(mon, "W"); time.sleep(1)
        m = len(serial())
        mon.key("ctrl-y"); time.sleep(2)
        check("REDO_INVALIDATED", serial()[m:].count("[EDIT] redo") == 0)
        # undo, then Ctrl+Shift+Z (alternate redo binding)
        mon.key("ctrl-z"); time.sleep(1)
        m = len(serial())
        mon.key("ctrl-shift-z"); time.sleep(1.2)
        check("REDO_SHIFT_Z", wait_for("[EDIT] redo", 10, m))
        # save (final content: XWone two one)
        m = len(serial())
        mon.key("f2"); time.sleep(1.5)
        check("SAVE", wait_for("[EDIT] saved /ED.TXT", 10, m))
    finally:
        stop(p)

    # ---------- boot 2: same data disk, verify content ----------
    p, mon = launch()
    try:
        check("BOOT2", boot_ready())
        type_text(mon, "mkbin\n"); time.sleep(1.5)
        type_text(mon, "ush\n")
        check("USH2", wait_for("ush: ring-3 shell", 25))
        time.sleep(1)
        m = len(serial())
        type_text(mon, "cat /ED.TXT\n")
        check("CONTENT", wait_for("XWone two one", 15, m))
        type_text(mon, "exit\n"); time.sleep(2)
        type_text(mon, "storagetest\n")
        check("KERNEL_BACK", wait_for("[NVMe STORAGE TEST] PASS", 30, m))
    finally:
        stop(p)

    print(f"artifacts: {TMP}")
    ok = all(checks)
    print(f"QEMU O10 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
