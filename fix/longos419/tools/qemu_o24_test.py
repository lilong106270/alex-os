#!/usr/bin/env python3
"""QEMU O24 acceptance: store signature policy switch.
sigpol= in /SYS.CFG (Settings > Appearance > Security row):
0 = unsigned packages install as before (default), 1 = signed
only. With the policy on, an unsigned package is refused with
"[STORE] refused unsigned" while a properly signed one still
installs (sig=ok). The policy persists across a power cycle;
turning it back off lets the unsigned package install (sig=none).
A test publisher key is provisioned as /PUBKEY.HEX like in O17."""
import hashlib, http.server, os, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o24-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


def sh(*a):
    return subprocess.run(a, check=True, capture_output=True).stdout


class Boot:
    def __init__(self, tag):
        self.tag = tag
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO24",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
        self.drain()
        self.pos = [640, 400]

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

    def wait_for(self, needle, timeout, since=0, count=1):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.serial()[since:].count(needle) >= count:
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
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def move_to(self, tx, ty):
        while self.pos != [tx, ty]:
            dx = tx - self.pos[0]; dy = ty - self.pos[1]
            dist = abs(dx) + abs(dy)
            if dist <= 500:
                sx, sy = tx, ty
            else:
                f = 500.0 / dist
                sx = self.pos[0] + int(dx * f); sy = self.pos[1] + int(dy * f)
            self.cmd(f"mouse_move {sx - self.pos[0]} {sy - self.pos[1]}", 0.35)
            self.pos = [sx, sy]
            time.sleep(2.2)

    def click(self, tx, ty):
        self.move_to(tx, ty)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.4)

    def stop(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


def fixtures():
    clock = open(os.path.join(ROOT, "build", "CLOCK.ELF"), "rb").read()
    http_dir = f"{TMP}/http"
    os.mkdir(http_dir)
    pem = f"{TMP}/testkey.pem"
    sh("openssl", "genpkey", "-algorithm", "ed25519", "-out", pem)
    pk = sh("openssl", "pkey", "-in", pem, "-pubout", "-outform", "DER")[-32:]

    good = clock + bytes(40000)
    open(f"{http_dir}/good.pkg", "wb").write(good)
    good_sig = sh("openssl", "pkeyutl", "-sign", "-inkey", pem, "-rawin",
                  "-in", f"{http_dir}/good.pkg").hex()
    open(f"{http_dir}/nosig.pkg", "wb").write(clock)
    cat = (
        "NOSIG|Plain Clock|No checksum, no signature|http://10.0.2.2:8123/nosig.pkg\n"
        f"GOODAPP|Signed Clock|A properly signed package|http://10.0.2.2:8123/good.pkg|{hashlib.sha256(good).hexdigest()}|{good_sig}\n"
    )
    open(f"{http_dir}/catalog.txt", "w").write(cat)
    handler = lambda *a, **k: http.server.SimpleHTTPRequestHandler(*a, directory=http_dir, **k)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 8123), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, pk.hex()


def main():
    srv, pubhex = fixtures()
    try:
        b = Boot("1")
        try:
            check("BOOT1_READY", b.wait_for("[NVMe STORAGE] READY", 180))
            time.sleep(2)
            b.type_text(f"write /PUBKEY.HEX {pubhex}\n")   # unlocks + provisions test key
            time.sleep(3)
            m = len(b.serial())
            b.type_text("gui settings\n")
            check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m))
            time.sleep(1)
            m = len(b.serial())
            b.click(528, 468)                        # O26: Security page
            check("SEC_PAGE", b.wait_for("[WM] settings page 8", 15, m))
            m = len(b.serial())
            b.click(700, 484)                        # signature policy row
            check("SIG_POLICY_ON", b.wait_for("[WM] sig policy 1", 15, m))
            time.sleep(1)
            b.type_text("poweroff\n")
            check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 30))
            time.sleep(3)
        finally:
            b.stop()

        b = Boot("2")
        try:
            check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
            time.sleep(2)
            m = len(b.serial())
            b.type_text("store\n")                   # unlocks; policy must have persisted
            check("CATALOG_2", b.wait_for("[STORE] catalog apps=00000002", 60, m))
            time.sleep(1)
            m = len(b.serial())
            b.click(844, 174)                        # NOSIG row: Install
            check("UNSIGNED_REFUSED", b.wait_for("[STORE] refused unsigned NOSIG", 120, m))
            check("NOSIG_NOT_INSTALLED", "[STORE] installed NOSIG" not in b.serial())
            time.sleep(1)
            m = len(b.serial())
            b.click(844, 226)                        # GOODAPP row: Install
            check("SIGNED_INSTALLS", b.wait_for("[STORE] installed GOODAPP", 180, m)
                  and "sig=ok" in b.serial()[m:])
            time.sleep(1)
            b.click(893, 82)                         # close the Store window
            time.sleep(1)
            m = len(b.serial())
            b.type_text("gui settings\n")
            check("SETTINGS_OPEN2", b.wait_for("[WM] open settings", 15, m))
            time.sleep(1)
            m = len(b.serial())
            b.click(528, 468)                        # O26: Security page
            check("SEC_PAGE2", b.wait_for("[WM] settings page 8", 15, m))
            m = len(b.serial())
            b.click(700, 484)                        # policy row again: back off
            check("SIG_POLICY_OFF", b.wait_for("[WM] sig policy 0", 15, m))
            time.sleep(1)
            b.click(1013, 202)                       # close Settings (O26: window 560 wide)
            time.sleep(1)
            m = len(b.serial())
            b.type_text("store\n")
            # The catalog is fetched once per boot and cached in the
            # store, so reopening logs no second "catalog apps=" line;
            # the window-open line is the reopen proof.
            check("STORE_REOPEN", b.wait_for("[WM] open store", 15, m))
            time.sleep(1)
            m = len(b.serial())
            b.click(844, 174)                        # NOSIG row again
            check("UNSIGNED_INSTALLS_NOW", b.wait_for("[STORE] installed NOSIG", 120, m)
                  and "sig=none" in b.serial()[m:])
            time.sleep(1)
            m = len(b.serial())
            b.type_text("storagetest\n")
            check("STORAGE_PASS", b.wait_for("[NVMe STORAGE TEST] PASS", 60, m))
            print(f"artifacts: {TMP}")
        finally:
            b.stop()
    finally:
        srv.shutdown()
    ok = all(checks)
    print(f"QEMU O24 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
