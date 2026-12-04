#!/usr/bin/env python3
"""QEMU o100 probe (native package manager): one boot. The test builds
three toy .apkg packages + INDEX.TXT into a serve dir, serves it over
host HTTP on a dynamic port, then drives the guest's pkg commands:
update -> list -> install hello -> run its script -> install data ->
checker script -> install badpkg (index sha256 wrong, must refuse) ->
install nosuch (must fail) -> remove hello -> checker says GONE,
data intact -> reinstall hello. Serial [PKG] markers are the verdicts."""
import hashlib, os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o100-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
checks = []


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


PORT = free_port()   # dynamic port + liveness probe (o99 r2 lesson)


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def apkg(files):
    """files: list of (abspath, bytes). Returns the .apkg bytes."""
    hdr = b"APKG1\n"
    for path, data in files:
        hdr += f"file {path} {len(data)} {sha(data)}\n".encode()
    hdr += b"DATA\n"
    return hdr + b"".join(d for _, d in files)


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

    def run_typed(self, text, marker, timeout):
        for _ in range(2):
            m = len(self.serial())
            self.type_text(text + "\n")
            if self.wait_for(marker, timeout, m):
                return True
        return False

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
        "-device", "nvme,serial=LONGOSO100,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def main():
    srv = os.path.join(TMP, "srv")
    os.makedirs(srv)
    hello = apkg([
        ("/usr/share/hello/hello.txt", b"HELLO-PKG-42\n"),
        ("/usr/local/bin/hellopkg",
         b"#!/bin/sh\ncat /usr/share/hello/hello.txt\necho SCRIPT-OK-42\n"),
    ])
    data = apkg([
        ("/usr/share/data/blob.txt", b"DATA-PKG-7\n"),
        ("/usr/local/bin/pkgcheck",
         b"#!/bin/sh\nif [ -f /usr/local/bin/hellopkg ]; then echo HELLO-PRESENT; "
         b"else echo HELLO-GONE; fi\ncat /usr/share/data/blob.txt\n"),
    ])
    bad = apkg([("/usr/share/badpkg/x.txt", b"BAD-DATA\n")])
    for fn, blob in (("hello.apkg", hello), ("data.apkg", data), ("badpkg.apkg", bad)):
        with open(os.path.join(srv, fn), "wb") as fh:
            fh.write(blob)
    with open(os.path.join(srv, "INDEX.TXT"), "w") as fh:
        fh.write(f"pkg hello 1.0 hello.apkg {len(hello)} {sha(hello)}\n")
        fh.write(f"pkg data 1.0 data.apkg {len(data)} {sha(data)}\n")
        fh.write(f"pkg badpkg 1.0 badpkg.apkg {len(bad)} {sha(b'not the package')}\n")
    httpd = subprocess.Popen(["python3", "-m", "http.server", str(PORT),
                              "--directory", srv, "--bind", "0.0.0.0"],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok_port = False
    for _ in range(50):
        try:
            c = socket.create_connection(("127.0.0.1", PORT), timeout=1); c.close(); ok_port = True; break
        except OSError:
            time.sleep(0.3)
    if not ok_port:
        print("SERVER DID NOT BIND", flush=True)
        return 1
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        b = Boot(drives(), "b1")
        check("READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        check("UPDATE", b.run_typed(f"pkg update http://10.0.2.2:{PORT}", "[PKG] update ok count=3", 180))
        m = len(b.serial()); b.type_text("pkg list\n")
        check("LIST_HELLO", b.wait_for("[PKG] pkg hello 1.0", 60, m))
        check("LIST_DONE", b.wait_for("[PKG] list done count=3", 60, m))
        check("INSTALL_HELLO", b.run_typed("pkg install hello", "[PKG] installed hello files=2", 180))
        check("RUN_HELLO_TXT", b.run_typed("lxrun /usr/bin/bash /usr/local/bin/hellopkg", "HELLO-PKG-42", 180))
        check("RUN_HELLO_SCRIPT", b.wait_for("SCRIPT-OK-42", 30))
        check("INSTALL_DATA", b.run_typed("pkg install data", "[PKG] installed data files=2", 180))
        check("CHECK_PRESENT", b.run_typed("lxrun /usr/bin/bash /usr/local/bin/pkgcheck", "HELLO-PRESENT", 180))
        check("CHECK_DATA", b.wait_for("DATA-PKG-7", 30))
        check("INSTALL_BAD_SHA", b.run_typed("pkg install badpkg", "sha256 mismatch - package refused", 180))
        check("INSTALL_NOSUCH", b.run_typed("pkg install nosuch", "[PKG] FAIL package not in index", 120))
        check("REMOVE_HELLO", b.run_typed("pkg remove hello", "[PKG] removed hello files=2", 120))
        check("CHECK_GONE", b.run_typed("lxrun /usr/bin/bash /usr/local/bin/pkgcheck", "HELLO-GONE", 180))
        check("CHECK_DATA_KEPT", b.wait_for("DATA-PKG-7", 30))
        check("REINSTALL_HELLO", b.run_typed("pkg install hello", "[PKG] installed hello files=2", 180))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
        b.stop()
    finally:
        httpd.terminate()
    print(f"O100 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
