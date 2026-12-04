#!/usr/bin/env python3
"""QEMU o137 test (P8): virtio-net on both transports.
  legacy: -device virtio-net-pci            (transitional, dev 0x1000)
  modern: -device virtio-net-pci,disable-legacy=on (dev 0x1041)
One boot per mode, same disks. Per mode: boot READY, [NET] virtio-net
line, DHCP lease, ICMP ping of the slirp gateway, and a real TCP+HTTP
fetch (host python http.server, guest `pkg update`) proving the TX/RX
path end to end. Serial markers are the verdicts.
Usage: qemu_o137_test.py   (runs both modes; RESULT: x/x PASS)
NOTE: this file previously held an unrelated o109-isolation probe
(p137 mmap replay); P8 reclaims the o137 number for virtio-net."""
import hashlib, os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o137-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
checks = []


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


PORT = free_port()


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def apkg(files):
    hdr = b"APKG1\n"
    for path, data in files:
        hdr += f"file {path} {len(data)} {sha(data)}\n".encode()
    hdr += b"DATA\n"
    return hdr + b"".join(d for _, d in files)


class Boot:
    def __init__(self, drives, tag, nic_args):
        self.log = f"{TMP}/serial-{tag}.log"
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "max", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd"]
        args += drives
        args += nic_args + ["-netdev", "user,id=n0",
                 "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
                 "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"]
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.s = None
        for _ in range(20):
            if self.p.poll() is not None:
                break
            try:
                self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.s.connect(self.sock)
                break
            except OSError:
                self.s.close()
                self.s = None
                time.sleep(0.5)
        if self.s is None:
            raise RuntimeError(f"QEMU for {tag} exited early rc={self.p.poll()}")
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
        "-device", "nvme,serial=LONGOSO137,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def run_mode(tag, nic_args, net_needle):
    b = Boot(drives(), tag, nic_args)
    try:
        check(f"{tag}_READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        check(f"{tag}_NET_LINE", b.wait_for(net_needle, 30))
        check(f"{tag}_DHCP", b.wait_for("[NET] dhcp ip=10.0.2.15", 120))
        check(f"{tag}_PING", b.run_typed("ping 10.0.2.2", "[NET] ping ok", 120))
        check(f"{tag}_TCP_HTTP", b.run_typed(f"pkg update http://10.0.2.2:{PORT}", "[PKG] update ok count=1", 180))
    finally:
        b.stop()


def main():
    srv = os.path.join(TMP, "srv")
    os.makedirs(srv)
    dummy = apkg([("/usr/share/dummy/dummy.txt", b"DUMMY-O137\n")])
    with open(os.path.join(srv, "dummy.apkg"), "wb") as fh:
        fh.write(dummy)
    with open(os.path.join(srv, "INDEX.TXT"), "w") as fh:
        fh.write(f"pkg dummy 1.0 dummy.apkg {len(dummy)} {sha(dummy)}\n")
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
        run_mode("legacy", ["-device", "virtio-net-pci,netdev=n0"], "[NET] virtio-net io=0x")
        run_mode("modern", ["-device", "virtio-net-pci,disable-legacy=on,netdev=n0"],
                 "[NET] virtio-net modern dev=0x1041")
    finally:
        httpd.terminate()
    print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
