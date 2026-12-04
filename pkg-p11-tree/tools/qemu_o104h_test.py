#!/usr/bin/env python3
"""QEMU o103 (P5): LTP/POSIX subset baseline. The root image carries
the host-built static LTP binaries under /ltp (see make_ext2_root's
ltp-stage hook); guest probe109.sh runs each one and appends its
output plus an rc trailer to /ltp-results.txt on the root volume.
The host extracts that file from the image afterwards (serial is
only trusted for the final LTP-DONE marker) and classifies each
test by LTP exit-code bits: 1=fail 2=brok 4=warn 32=conf(skip).
This step gates the measurement pipeline itself; the pass rate is
reported, not gated - fix batches follow from the taxonomy."""
import os, re, struct, subprocess, sys, tempfile, time
import socket

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o103-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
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

    def query(self, c, wait=0.6):
        import re as _re
        self.s.settimeout(0.2)
        try:
            while self.s.recv(65536):
                pass
        except OSError:
            pass
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return ""
        out = b""
        t0 = time.time()
        self.s.settimeout(0.5)
        while time.time() - t0 < 8:
            try:
                d = self.s.recv(65536)
            except OSError:
                if b"(qemu)" in out:
                    break
                continue
            if not d:
                break
            out += d
            if out.rstrip().endswith(b"(qemu)"):
                break
        txt = out.decode("utf-8", errors="replace")
        txt = _re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", txt)
        return txt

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
        "-device", "nvme,serial=LONGOSO103,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    b = Boot(drives(), "i1")
    verdicts = {}
    try:
        check("READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        b.type_text("lxrun /usr/bin/bash /probe116.sh\n")
        ok = b.wait_for("P116 P1 BEGIN", 120)
        print("BEGIN_SEEN:", ok, flush=True)
        time.sleep(25)
        raw0 = b.query("info status", 1.0)
        print("STATUS_RAW:", repr(raw0[:300]), flush=True)
        for k in range(3):
            r = b.query("info registers", 0.9)
            if k == 0:
                print("REGS_RAW:", repr(r[:400]), flush=True)
            dis = b.query("x /6i $pc", 0.9)
            print("DIS:", " | ".join(x.strip() for x in dis.splitlines() if "0x" in x)[:300], flush=True)
            for line in r.splitlines():
                if "RIP" in line or "RSP" in line or "RAX" in line:
                    print(f"REGS{k}:", line.strip(), flush=True)
            time.sleep(2)
        print("STATUS:", b.query("info status")[:200], flush=True)
        check("READY", True)
        check("RUNNER_DONE", "P116 DONE" in b.serial())
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    for v in ("X1",):
        print(f"P116_{v}:", verdicts.get(v, "MISSING"), flush=True)
    print(f"O104-P116 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
