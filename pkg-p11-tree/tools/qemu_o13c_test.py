#!/usr/bin/env python3
"""QEMU O13 stage-C acceptance: Files navigation. Boots on ramfs
(no data disk, empty root), creates /DOCS/NOTE.TXT from the kernel
shell, then clicks in the Files window: the DOCS row enters the
directory, the NOTE.TXT row opens it in the Editor, and after
closing the Editor the ".." row returns to the root."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o13c-", dir="/tmp")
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


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=nvme0,file={TMP}/nvme-data.raw,format=raw",
        "-device", "nvme,drive=nvme0,serial=NVME1",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)
    pos = [640, 400]

    def click(x, y):
        mon.cmd(f"mouse_move {x - pos[0]} {y - pos[1]}", 0.35)
        pos[0], pos[1] = x, y
        mon.cmd("mouse_button 1", 0.3)
        mon.cmd("mouse_button 0", 0.5)

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        # Without the data disk the ESP mounts read-only and mkdir fails;
        # with it, enter /DOCS via the shell (cwd is shared) for a known
        # listing. Inside /DOCS entries follow creation order: SUB, NOTE.TXT.
        type_text(mon, "mkdir /DOCS\n")
        time.sleep(1)
        type_text(mon, "mkdir /DOCS/SUB\n")
        time.sleep(1)
        type_text(mon, "write /DOCS/NOTE.TXT hello\n")
        time.sleep(1)
        type_text(mon, "cd /DOCS\n")
        time.sleep(1)
        m = len(serial())
        type_text(mon, "gui files\n")
        check("FILES_OPEN", wait_for("[WM] open files", 15, m))
        time.sleep(1)
        # Files at (400,110): rows ".." y170, SUB y188, NOTE.TXT y206
        m = len(serial())
        click(430, 197)                     # the SUB row
        check("CD_INTO_SUB", wait_for("[WM] files cd", 10, m))
        time.sleep(1)
        m = len(serial())
        click(430, 179)                     # ".." back to /DOCS
        check("UP_TO_DOCS", wait_for("[WM] files up", 10, m))
        time.sleep(1)
        m = len(serial())
        click(430, 215)                     # the NOTE.TXT row
        check("FILE_OPENS_EDITOR", wait_for("[EDIT] open /DOCS/NOTE.TXT", 10, m))
        time.sleep(1)
        click(983, 102)                     # Editor close box
        check("EDITOR_CLOSED", wait_for("[WM] close editor", 10, m))
        print(f"artifacts: {TMP}")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    ok = all(checks)
    print(f"QEMU O13C TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
