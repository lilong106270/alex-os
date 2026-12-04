#!/usr/bin/env python3
"""QEMU O58 acceptance, Android route step A-1: dynamic linking.

Boots the standard UEFI disk plus the FAT32/WAL data disk built by
make_dyn_disk.py (a dynamic musl binary + its loader + a shared lib).
The guest runs `lxrun /DYNHELLO`: the kernel must load the PT_INTERP
interpreter, hand it a correct auxv (AT_BASE/AT_PHDR/AT_ENTRY), and
the loader must resolve the binary's DT_NEEDED (an absolute-path lib
plus libc.so via the /lib search path), run main, print
"DYN-HELLO GREET-FROM-SHARED-LIB 42" and exit 0.

Sample artifacts are built by the test itself from tools/dynsrc/
(main.c + greet.c) with musl-gcc; the DT_NEEDED string is patched to
the absolute guest path /LIBG.SO and the interpreter to /LD.SO.
"""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o58-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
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
                "-cpu", "qemu64", "-m", "512",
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
        for ch in text:
            if ch == "\n": self.key("ret")
            elif ch == " ": self.key("spc")
            elif ch == "/": self.key("slash")
            elif ch == ".": self.key("dot")
            elif ch == "-": self.key("minus")
            elif ch == "_": self.key("shift-minus")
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


def build_samples():
    src = os.path.join(HERE, "dynsrc")
    out = f"{TMP}/dynhello"
    subprocess.check_call(["musl-gcc", "-fPIC", "-shared", "-o", f"{TMP}/libgreet.so",
                           os.path.join(src, "greet.c")])
    subprocess.check_call(["musl-gcc", "-o", out, os.path.join(src, "main.c"),
                           "-L", TMP, "-lgreet", "-Wl,--dynamic-linker,/LD.SO"])
    d = bytearray(open(out, "rb").read())
    old, new = b"libgreet.so\x00", b"/LIBG.SO\x00\x00\x00\x00"
    assert old in d
    open(out, "wb").write(bytes(d.replace(old, new)))
    ld = subprocess.check_output(["readlink", "-f", "/lib/ld-musl-x86_64.so.1"]).decode().strip()
    return out, ld


def main():
    dynhello, ld = build_samples()
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_dyn_disk.py"),
                           "--bin", dynhello, "--ld", ld,
                           "--lib", f"{TMP}/libgreet.so",
                           "--out", f"{TMP}/dyn-data.raw"])
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/dyn-data.raw",
        "-device", "nvme,serial=LONGOSO58,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/FAT32/WAL writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /DYNHELLO\n")
        check("DYN_OUTPUT", b.wait_for("DYN-HELLO GREET-FROM-SHARED-LIB 42", 120, m))
        check("RUN_RC0", b.wait_for("[LX] runpath rc=00000000 code=00000000", 60, m))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    print(f"O58 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
