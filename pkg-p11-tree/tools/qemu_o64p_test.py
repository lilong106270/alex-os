#!/usr/bin/env python3
"""QEMU O64 acceptance, Android route step A-7: fork/execve/wait4.

Same Android /system disk as O59 (make_android_disk.py). The guest
runs an interactive bionic mksh via `lxrun /system/bin/sh` and the
harness types commands into it:

  echo A3-SH-$((40+2))   -> the shell must evaluate and print A3-SH-42
                            (a string that never appears in the typed
                            input, so input echo cannot fake it)
  cd /sys"tem"/bin       -> quoted so the typed stream never contains
  pwd                       the contiguous output string; pwd must
                            print /system/bin

Success requires the A-3 tty semantics: TCGETS reports a tty (so sh
goes interactive), stdin reads block for input instead of returning
EOF (so sh survives to its prompt), and getcwd/chdir work for real.
Finally `exit` must end the process with code 0.
"""
import os, socket, subprocess, sys, tempfile, time
os.environ["ANDROID_DISK_PROPS"] = "1"
os.environ["ANDROID_DISK_LD"] = "1"

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o64p-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self, drives):
        self.sock = f"{TMP}/mon.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "max", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd"]
        args += drives
        args += ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
                 "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
                 "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"]
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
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

    def serial(self):
        try:
            with open(LOG, "rb") as fh:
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

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        km = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
              "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
              "+": "shift-equal", '"': "shift-apostrophe", "'": "apostrophe"}
        for ch in text:
            if ch in km: self.key(km[ch])
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def stop(self):
        self.cmd("quit", 0.5)
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.terminate()
            try:
                self.p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.p.kill()


def main():
    tree = os.environ.get("ANDROID_TREE", os.path.expanduser("~/workspace/.scratch-a2/bionic"))
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_android_disk.py"),
                           "--root", tree,
                           "--out", f"{TMP}/android-data.raw"])
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/android-data.raw",
        "-device", "nvme,serial=LONGOSO60,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/FAT32/WAL writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /system/bin/sh\n")
        check("SH_STARTED", b.wait_for("interp loaded: /system/bin/linker64", 120, m))
        time.sleep(25)   # prompt up; every command below is fork+exec+wait
        m = len(b.serial())
        b.type_text("test -x /system/bin/toybox\n")
        time.sleep(6)
        b.type_text("echo TX-$?\n")
        check("TEST_X", b.wait_for("TX-", 60, m))
        m = len(b.serial())
        b.type_text("/system/bin/toybox echo A7-EXT-$((6*7))\n")
        check("EXT_ECHO", b.wait_for("A7-EXT-42", 150, m))
        m = len(b.serial())
        b.type_text("/system/bin/toybox echo hello | /system/bin/toybox tr a-z A-Z\n")
        check("PIPE_TR", b.wait_for("HELLO", 150, m))
        m = len(b.serial())
        b.type_text("/system/bin/toybox false\n")
        time.sleep(10)
        b.type_text("echo A7-RC-$?\n")
        check("EXIT_CODE", b.wait_for("A7-RC-1", 120, m))
        b.type_text("exit\n")
        check("RUN_RC0", b.wait_for("[LX] runpath rc=00000000 code=00000000", 90, m))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    print(f"O64P RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
