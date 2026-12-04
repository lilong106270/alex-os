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
TMP = tempfile.mkdtemp(prefix="longos419-o120f-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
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
        "-device", "nvme,serial=LONGOSO103,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def wait_done(b, cap=1500, stall=240):
    """LTP-DONE watch with a stall guard: a test wedged inside a
    syscall cannot be SIGKILLed by the guest watchdog (b3's mmap11
    sat for 20 minutes), so if the TESTING progress lines stop for
    `stall` seconds the run is cut and partial results extracted."""
    t0 = time.time()
    last_n = -1
    last_t = time.time()
    while time.time() - t0 < cap:
        s = b.serial()
        if "LTP-DONE" in s:
            return True
        n = s.count("TESTING ")
        if n != last_n:
            last_n = n
            last_t = time.time()
        elif time.time() - last_t > stall:
            return False
        time.sleep(10)
    return False


def extract_results():
    img = f"{TMP}/ext2-data.raw"
    part = f"{TMP}/root-part.img"
    with open(img, "rb") as f:
        f.seek(1024)
        ent = f.read(128)
    first_lba = struct.unpack("<Q", ent[32:40])[0]
    if first_lba == 0:
        return None
    subprocess.check_call(["dd", f"if={img}", f"of={part}", "bs=512",
                           f"skip={first_lba}", "status=none"])

    def dcat(path):
        r = subprocess.run(["debugfs", "-R", f"cat {path}", part],
                           capture_output=True, text=True)
        return r.stdout if r.returncode == 0 else ""

    order = dcat("/ltp/order.txt").split()
    chunks = []
    for n in order:
        chunks.append(dcat(f"/ltp-out/{n}.txt"))
    return "\n".join(chunks)


def fsck_vals(s):
    m = re.search(r"\[FSCK\][^\n]*", s)
    if not m: return None
    return {k: int(v, 16) for k, v in re.findall(r"([a-z-]+)=([0-9a-fA-F]+)", m.group(0))}

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "6144"])
    b = Boot(drives(), "f1")
    try:
        check("READY1", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        b.type_text("lxrun /p154\n")
        ok = b.wait_for("P154A", 600)
        check("P154A_RAN", ok)
        s = b.serial()
        i = s.rfind("FAIL:")
        print("GUEST1 LASTFAIL:", s[i:i+160].replace("\r", "") if i >= 0 else "(none)")
        check("P154A_PASS", "P154A PASS" in s)
    finally:
        b.stop()
    b2 = Boot(drives(), "f2")
    try:
        check("READY2", b2.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        fv = fsck_vals(b2.serial())
        print("FSCK2:", fv)
        check("FSCK_CLEAN", bool(fv) and fv.get("leaks") == 0 and fv.get("dbl") == 0 and fv.get("ref-fixed") == 0 and fv.get("ino-fixed") == 0)
        b2.type_text("lxrun /p154\n")
        ok = b2.wait_for("P154B", 600)
        check("P154B_RAN", ok)
        s2 = b2.serial()
        i = s2.rfind("FAIL:")
        print("GUEST2 LASTFAIL:", s2[i:i+160].replace("\r", "") if i >= 0 else "(none)")
        check("P154B_PASS", "P154B PASS" in s2)
    finally:
        b2.stop()
    img = f"{TMP}/ext2-data.raw"; part = f"{TMP}/root-part.img"
    with open(img, "rb") as fh:
        fh.seek(1024); ent = fh.read(128)
    first_lba = struct.unpack("<Q", ent[32:40])[0]
    subprocess.check_call(["dd", f"if={img}", f"of={part}", "bs=512",
                           f"skip={first_lba}", "status=none"])
    r = subprocess.run(["e2fsck", "-n", part], capture_output=True, text=True)
    print("E2FSCK rc:", r.returncode)
    print("E2FSCK tail:", (r.stdout + r.stderr).strip().splitlines()[-3:])
    check("E2FSCK_CLEAN", r.returncode == 0)
    print(f"O124 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
