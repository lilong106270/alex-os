#!/usr/bin/env python3
"""QEMU o101 probe (P5 opener): two low-address ET_EXEC processes alive
at once must not see each other's stack/bss/heap. The host builds
mp101.c with musl-gcc -static (classic 0x400000 layout) into
/tmp/mp101; make_ext2_root copies it to /mp101 when present. Guest
probe108.sh runs two exec'd instances concurrently, then a fork pair;
each worker pattern-verifies stack+bss+heap for ~3 s. Any BAD* line in
the serial log is cross-process aliasing."""
import os, struct, subprocess, sys, tempfile, time
import socket

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o101-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self, drives, tag):
        self.log = f"{TMP}/serial-{tag}.log"
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "max", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd"]
        args += drives
        args += ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
                 "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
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
        self.drain()

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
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
              "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
              "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
              "&": "shift-7", "%": "shift-5", "@": "shift-2",
              ":": "shift-semicolon", "=": "equal", ";": "semicolon"}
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


def drives():
    return [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO101,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def main():
    subprocess.check_call(["musl-gcc", "-static", "-O2", "-o", "/tmp/mp101",
                           os.path.join(HERE, "mp101.c")])
    with open("/tmp/mp101", "rb") as fh:
        hdr = fh.read(20)
    etype = struct.unpack_from("<H", hdr, 16)[0]
    if etype != 2:
        print(f"mp101 is not ET_EXEC (type={etype})", flush=True)
        return 1
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    b = Boot(drives(), "b1")
    check("READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
    b.type_text("lxrun /usr/bin/bash /probe108.sh\n")
    check("PAIR_A_OK", b.wait_for("MP101 A OK", 420))
    check("PAIR_B_OK", b.wait_for("MP101 B OK", 60))
    check("PAIRDONE", b.wait_for("MP101 PAIRDONE", 60))
    check("FORK_PARENT_OK", b.wait_for("MP101 PARENT OK", 300))
    check("FORK_CHILD_OK", b.wait_for("MP101 CHILD OK", 60))
    check("FORK_VERDICT", b.wait_for("MP101 FORKVERDICT parent=0 child=0", 60))
    s = b.serial()
    check("NO_BAD", "BADSTACK" not in s and "BADBSS" not in s and "BADHEAP" not in s and "NOHEAP" not in s)
    check("NO_TRIPLE", "triple" not in s.lower())
    b.stop()
    print(f"O101 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
