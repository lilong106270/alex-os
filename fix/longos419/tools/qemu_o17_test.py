#!/usr/bin/env python3
"""QEMU O17 acceptance: Ed25519-signed store packages.
A test publisher key is provisioned as /PUBKEY.HEX (overriding the
compiled-in key). GOODAPP (42,256 B) carries a matching SHA-256 and
a test-key signature -> installs with sig=ok and runs. EVILAPP's
SHA-256 matches its own bytes (a MITM who swaps package + hash)
but its signature comes from an ATTACKER key -> refused twice.
NOSIG (no optional fields) still installs with sig=none."""
import hashlib, http.server, os, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o17-", dir="/tmp")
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


def sh(*a):
    return subprocess.run(a, check=True, capture_output=True).stdout


def keypair(name):
    pem = f"{TMP}/{name}.pem"
    sh("openssl", "genpkey", "-algorithm", "ed25519", "-out", pem)
    pk = sh("openssl", "pkey", "-in", pem, "-pubout", "-outform", "DER")[-32:]
    return pem, pk


def sign(pem, path):
    return sh("openssl", "pkeyutl", "-sign", "-inkey", pem, "-rawin", "-in", path)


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

    pos = [640, 400]

    def click_abs(self, tx, ty):
        self.cmd(f"mouse_move {tx - self.pos[0]} {ty - self.pos[1]}", 0.35)
        self.pos = [tx, ty]
        time.sleep(0.5)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)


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


def fixtures():
    clock = open(os.path.join(ROOT, "build", "CLOCK.ELF"), "rb").read()
    http_dir = f"{TMP}/http"
    os.mkdir(http_dir)
    test_pem, test_pk = keypair("testkey")
    atk_pem, _ = keypair("attacker")

    good = clock + bytes(40000)
    open(f"{http_dir}/good.pkg", "wb").write(good)
    good_sig = sign(test_pem, f"{http_dir}/good.pkg").hex()

    evil = clock + bytes(41000)
    open(f"{http_dir}/evil.pkg", "wb").write(evil)
    evil_sig = sign(atk_pem, f"{http_dir}/evil.pkg").hex()   # attacker key!

    open(f"{http_dir}/nosig.pkg", "wb").write(clock)
    cat = (
        f"GOODAPP|Signed Clock|A properly signed package|http://10.0.2.2:8123/good.pkg|{hashlib.sha256(good).hexdigest()}|{good_sig}\n"
        f"EVILAPP|Forged Clock|Hash matches, signature forged|http://10.0.2.2:8123/evil.pkg|{hashlib.sha256(evil).hexdigest()}|{evil_sig}\n"
        "NOSIG|Plain Clock|No checksum, no signature|http://10.0.2.2:8123/nosig.pkg\n"
    )
    open(f"{http_dir}/catalog.txt", "w").write(cat)
    handler = lambda *a, **k: http.server.SimpleHTTPRequestHandler(*a, directory=http_dir, **k)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 8123), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, test_pk.hex()


def main():
    srv, pubhex = fixtures()
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-smp", "2", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO17",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)

    def type_text(text):
        for ch in text:
            mon.key(key_of(ch))

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        type_text(f"write /PUBKEY.HEX {pubhex}\n")
        time.sleep(3)
        m = len(serial())
        type_text("store\n")
        check("CATALOG_3", wait_for("[STORE] catalog apps=00000003", 60, m))
        time.sleep(1)
        m = len(serial())
        mon.click_abs(844, 174)
        check("GOOD_INSTALL_SIGOK", wait_for("[STORE] installed GOODAPP", 180, m)
              and "sig=ok" in serial()[m:])
        time.sleep(1)
        m = len(serial())
        mon.click_abs(844, 174)   # now the Run button
        check("GOOD_RUNS", wait_for("CLOCK-OK window open", 90, m))
        time.sleep(1)
        mon.click_abs(713, 302)   # close the clock window
        time.sleep(1)
        m = len(serial())
        mon.click_abs(844, 226)   # EVILAPP row
        check("EVIL_REJECTED", wait_for("[STORE] rejected EVILAPP bad signature", 180, m))
        time.sleep(1)
        mon.click_abs(844, 226)
        check("EVIL_REJECTED_TWICE", wait_for("[STORE] rejected EVILAPP bad signature", 180, m, count=2))
        time.sleep(1)
        m = len(serial())
        mon.click_abs(844, 278)   # NOSIG row
        check("NOSIG_INSTALL", wait_for("[STORE] installed NOSIG", 120, m)
              and "sig=none" in serial()[m:])
        time.sleep(1)
        m = len(serial())
        type_text("storagetest\n")
        check("STORAGE_PASS", wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        print(f"artifacts: {TMP}")
    finally:
        srv.shutdown()
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    ok = all(checks)
    print(f"QEMU O17 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
