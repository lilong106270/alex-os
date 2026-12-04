#!/usr/bin/env python3
"""QEMU O67 acceptance, Android route step A-8 stage 2a: the REAL
servicemanager from the redroid image, driven by the REAL `service`
client, over the in-kernel binder driver.

Disk: make_android_disk.py with ANDROID_DISK_SM (servicemanager +
service + the libbinder closure), ANDROID_DISK_PROPS and
ANDROID_DISK_LD, matching the A-5/A-6 setup.

Flow (interactive bionic mksh):
  /system/bin/servicemanager &   -> must load, become context manager
                                    and sit in its looper (no crash,
                                    no CANNOT LINK)
  service list                   -> "Found 0 services:" proves a real
                                    libbinder client round-tripped a
                                    pure-data parcel through the real
                                    servicemanager
  service check servicemanager   -> "not found" proves CHECK_SERVICE
                                    round-trips too
"""
import os, socket, subprocess, sys, tempfile, time
os.environ["ANDROID_DISK_SM"] = "1"
os.environ["ANDROID_DISK_PROPS"] = "1"
os.environ["ANDROID_DISK_LD"] = "1"

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o67-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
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
              "+": "shift-equal", "*": "shift-8", "|": "shift-backslash", "?": "shift-slash",
              '"': "shift-apostrophe", "'": "apostrophe", "&": "shift-7"}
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
    print(f"android disk: {TMP}/android-data.raw", flush=True)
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
        b.type_text("echo RDY-$((6*7))\n")
        check("SH_UP", b.wait_for("RDY-42", 240, m))
        m = len(b.serial())
        b.type_text("/system/bin/servicemanager &\n")
        time.sleep(20)
        s = b.serial()
        check("SM_LOADED", "CANNOT LINK" not in s[m:] and "process killed" not in s[m:])
        b.type_text("/system/bin/service list\n")
        check("LIST_OK", b.wait_for("Found 0 services", 240, m))
        b.type_text("/system/bin/service check servicemanager\n")
        check("CHECK_OK", b.wait_for("not found", 240, m))
        b.type_text("true\n")
        b.type_text("exit\n")
        check("RUN_RC0", b.wait_for("[LX] runpath rc=00000000 code=00000000", 120, m))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    print(f"O67 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
