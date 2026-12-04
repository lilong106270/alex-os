#!/usr/bin/env python3
"""QEMU O16 acceptance: pinyin IME in the editor.
Ctrl+Space turns the IME on; "ni" shows a candidate bar (pixel
check), digit 1 commits U+4F60 (you), "hao" + Space commits U+597D
(hao), "zhongguo" + Space + Space commits U+4E2D then U+56FD
(continuous segmentation), one Backspace deletes a whole character
(proven by the saved byte count 12 -> 9), F2 saves."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o16-", dir="/tmp")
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


def count_color(path, rgb):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    pix = parts[3]
    n = 0
    for i in range(0, len(pix) - 2, 3):
        if pix[i] == rgb[0] and pix[i + 1] == rgb[1] and pix[i + 2] == rgb[2]:
            n += 1
    return n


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
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return
        time.sleep(wait)
        try:
            self.drain()
        except OSError:
            pass

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout, since=0, count=1):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if serial()[since:].count(needle) >= count:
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


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO16",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)

    def type_text(text, gap=0.0):
        for ch in text:
            mon.key(key_of(ch))
            if gap:
                time.sleep(gap)

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        m = len(serial())
        type_text("edit /IME.TXT\n")
        check("EDITOR_OPEN", wait_for("[EDIT] open /IME.TXT", 30, m))
        time.sleep(1.5)
        # click into the text area to give the editor key focus
        mon.cmd("mouse_move -380 -245", 0.4)
        time.sleep(0.6)
        mon.cmd("mouse_button 1", 0.3)
        time.sleep(0.5)
        mon.cmd("mouse_button 0", 0.3)
        time.sleep(1)
        m = len(serial())
        mon.key("ctrl-spc")
        check("IME_ON", wait_for("[IME] on", 15, m))
        time.sleep(0.5)
        mon.cmd(f"screendump {TMP}/before.ppm", 1.2)
        bar_before = count_color(f"{TMP}/before.ppm", (0x2A, 0x3C, 0x4C))
        type_text("ni", gap=0.3)
        time.sleep(1.2)
        mon.cmd(f"screendump {TMP}/comp.ppm", 1.2)
        bar_after = count_color(f"{TMP}/comp.ppm", (0x2A, 0x3C, 0x4C))
        check("CAND_BAR", bar_after > bar_before + 1500)
        m = len(serial())
        mon.key("1")
        check("COMMIT_NI", wait_for("[IME] commit U+00004F60", 15, m))
        time.sleep(0.5)
        m = len(serial())
        type_text("hao", gap=0.3)
        time.sleep(0.8)
        mon.key("spc")
        check("COMMIT_HAO", wait_for("[IME] commit U+0000597D", 15, m))
        time.sleep(0.5)
        m = len(serial())
        type_text("zhongguo", gap=0.25)
        time.sleep(0.8)
        mon.key("spc")
        # O34: Space now commits the whole phrase ZHONGGUO at once;
        # Esc drops the association bar the commit arms.
        check("COMMIT_ZHONG", wait_for("[IME] commit U+00004E2D", 15, m))
        time.sleep(0.8)
        mon.key("esc")
        time.sleep(0.5)
        # one Backspace removes the whole 3-byte character
        mon.key("backspace")
        time.sleep(0.8)
        m = len(serial())
        mon.key("f2")
        check("SAVED_9_BYTES", wait_for("[EDIT] saved /IME.TXT bytes=00000009", 20, m))
        m = len(serial())
        mon.key("ctrl-spc")
        check("IME_OFF", wait_for("[IME] off", 15, m))
        print(f"artifacts: {TMP}")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    ok = all(checks)
    print(f"QEMU O16 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
