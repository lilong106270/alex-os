#!/usr/bin/env python3
"""QEMU O12 stage-B acceptance: the start menu. Click the LongOS
taskbar block -> menu opens (serial log + panel pixels); click the
Files item -> Files window opens; reopen the menu and click Power
off -> ACPI S5 shuts the VM down (QEMU exits on its own)."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o12b-", dir="/tmp")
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
            return   # monitor gone: the VM powered off mid-click (success path)
        time.sleep(wait)
        try:
            self.drain()
        except OSError:
            pass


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


def ink(ppm_path, x0, y0, x1, y1, bg=(16, 24, 32)):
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
        "-device", "nvme,drive=d1,serial=LONGOSO12B",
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
        check("BOOT_READY", wait_for("[SCHED] preemptive", 120))
        time.sleep(2)
        m = len(serial())
        click(48, 785)                      # the LongOS start block
        check("MENU_OPEN_LOG", wait_for("[WM] menu open", 10, m))
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/menu.ppm", 1.2)
        # menu panel: x 4..220, y 490..768 at 1280x800
        check("MENU_PANEL_INK", ink(f"{TMP}/menu.ppm", 10, 500, 214, 760) > 2500)
        m = len(serial())
        click(396, 539)                     # O18 launcher grid: Files tile
        check("MENU_FILES_OPENS", wait_for("[WM] open files", 10, m))
        time.sleep(1)
        click(48, 785)                      # reopen the menu
        check("MENU_REOPEN", wait_for("[WM] menu open", 10, m))
        m = len(serial())
        click(356, 734)                     # O18 launcher: Power off button
        check("MENU_POWEROFF_LOG", wait_for("[WM] menu poweroff", 10, m))
        # ACPI S5: QEMU exits by itself
        t0 = time.time()
        while time.time() - t0 < 30 and p.poll() is None:
            time.sleep(0.5)
        check("VM_POWERED_OFF", p.poll() is not None)
        print(f"artifacts: {TMP}")
    finally:
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=10)
            except subprocess.TimeoutExpired:
                p.kill()
    ok = all(checks)
    print(f"QEMU O12B TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
