#!/usr/bin/env python3
"""QEMU O14 acceptance: streaming store installs + SHA-256 checks.
A host HTTP server offers a 3-entry catalog:
  BIGCLK - CLOCK.ELF padded to 42,256 bytes (over the old 16 KB cap),
           with a correct SHA-256: must install (sha256=ok) and run.
  BADCLK - same file, all-zero SHA-256: must be refused, twice (the
           second refusal proves no file was left installed).
  CLOCK  - plain small app, no checksum field: installs (sha256=none).
Ends with storagetest to prove the fs survived the big writes."""
import hashlib, os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o14-", dir="/tmp")

# --- web fixture ---
WEB = os.path.join(TMP, "web")
os.makedirs(os.path.join(WEB, "apps"))
clock = open(os.path.join(ROOT, "build", "CLOCK.ELF"), "rb").read()
big = clock + bytes((i * 7 + 3) & 0xFF for i in range(40000))
open(os.path.join(WEB, "apps", "CLOCK.ELF"), "wb").write(clock)
open(os.path.join(WEB, "apps", "BIGCLK.ELF"), "wb").write(big)
sha = hashlib.sha256(big).hexdigest()
with open(os.path.join(WEB, "catalog.txt"), "w") as fh:
    fh.write("# O14 test catalog\n")
    fh.write(f"BIGCLK|Big Clock|Padded past the old 16K cap|http://10.0.2.2:8123/apps/BIGCLK.ELF|{sha}\n")
    fh.write(f"BADCLK|Bad Clock|Wrong checksum - must be refused|http://10.0.2.2:8123/apps/BIGCLK.ELF|{'0' * 64}\n")
    fh.write("CLOCK|Clock|No checksum field|http://10.0.2.2:8123/apps/CLOCK.ELF\n")
srv = subprocess.Popen(["python3", "-m", "http.server", "8123", "--directory", WEB],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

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
        "-device", "nvme,drive=d1,serial=LONGOSO14",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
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
        mon.cmd("mouse_button 0", 0.6)

    def type_text(text):
        for ch in text:
            mon.key(key_of(ch))

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        m = len(serial())
        type_text("store\n")
        check("CATALOG_3", wait_for("[STORE] catalog apps=00000003", 40, m))
        time.sleep(1)
        m = len(serial())
        click(844, 174)                     # BIGCLK Install
        check("BIG_INSTALLED", wait_for("[STORE] installed BIGCLK", 60, m))
        check("BIG_SHA_OK", "sha256=ok" in serial()[m:])
        check("BIG_SIZE", "bytes=0000A510" in serial()[m:])   # 42,256 bytes
        time.sleep(1)
        m = len(serial())
        click(844, 174)                     # now Run
        check("BIG_RUNS", wait_for("CLOCK-OK", 30, m))
        time.sleep(2)
        m = len(serial())
        click(713, 302)                     # clock window close box
        closed = wait_for("clock: closed", 15, m)
        if not closed:                      # loaded-host timing: click once more
            click(713, 302)
            closed = wait_for("clock: closed", 15, m)
        check("CLOCK_CLOSED", closed)
        time.sleep(1)
        m = len(serial())
        click(844, 226)                     # BADCLK Install
        check("BAD_REFUSED", wait_for("[STORE] rejected BADCLK sha256 mismatch", 60, m))
        time.sleep(1)
        click(844, 226)                     # still Install (not Run): refused again
        check("BAD_REFUSED_TWICE", wait_for("[STORE] rejected BADCLK", 60, m, count=2))
        time.sleep(1)
        m = len(serial())
        click(844, 278)                     # CLOCK Install (no checksum)
        check("PLAIN_INSTALLED", wait_for("[STORE] installed CLOCK", 40, m))
        check("PLAIN_NO_SHA", "sha256=none" in serial()[m:])
        m = len(serial())
        type_text("storagetest\n")
        check("STORAGE_OK", wait_for("[NVMe STORAGE TEST] PASS", 40, m))
        print(f"artifacts: {TMP}")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
        srv.terminate()
    ok = all(checks)
    print(f"QEMU O14 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
