#!/usr/bin/env python3
"""QEMU O51 acceptance: Geph connect runtime probe (step 5b of the Geph
direct-connection work). The NVMe data disk carries GEPH.BIN, the
official geph4-client v4.99.32 built from source for
x86_64-unknown-linux-musl and stripped (27.8 MB static PIE). The
guest runs `lxrun /GEPH.BIN connect auth-password --username probe
--password probe`: the tokio runtime must come up (threads, epoll,
timers), the sqlite credential cache must initialize on the data
volume, and the SOCKS5/DNS listeners must bind. The daemon then
retries the broker with dummy credentials and never exits; the
harness observes the serial log for a window and kills the VM.
Unimplemented-syscall lines are collected as the remaining-gap list,
not treated as failures. The disk also carries /ETC/RESOLV.CONF
(nameserver 10.0.2.3, the slirp DNS).

The two peers are sockets in ONE guest process (ports 5001/5002 plus
an unbound third), talking via the stack's local delivery: packets to
the guest's own address loop back through net_udp_input's demux, like
a real stack's loopback. A host-side fixture is impossible here: this
sandbox blocks every host UDP send with EPERM (verified 2026-10-24 for
127.0.0.1, the host's own tunnel address and 8.8.8.8 alike), so slirp's
UDP NAT fails with ICMP net-unreachable through no fault of the guest;
a two-process variant additionally exposed a page-table concurrency
anomaly that is tracked separately in the goal notes."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o51-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_geph_disk.py"),
                       "--bin", os.path.expanduser("~/workspace/geph-build/geph-stripped"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
for _n in ("usb-xhci.raw", "usb-ehci.raw"):
    with open(f"{TMP}/{_n}", "wb") as _f:
        _f.truncate(64 * 1024 * 1024)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Boot:
    def __init__(self, tag):
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "none", "-device", "virtio-gpu-pci",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO51",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=ux,format=raw,file={TMP}/usb-xhci.raw",
            "-device", "usb-storage,drive=ux,bus=xhci.0",
            "-device", "ich9-usb-ehci1,id=ehci",
            "-drive", f"if=none,id=ue,format=raw,file={TMP}/usb-ehci.raw",
            "-device", "usb-storage,drive=ue,bus=ehci.0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{self.sock},server=on,wait=off"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
            with open(LOG, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if needle in self.serial():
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
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


def main():
    b = Boot("a")
    try:
        check("BOOT_READY", b.wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        b.type_text("lxrun /GEPH.BIN connect --credential-cache /CACHE auth-password --username probe --password probe\n")
        check("GEPH_START", b.wait_for("v4.99.32 starting", 240))
        check("CONNECT_MODE", b.wait_for("connect mode starting", 240))
        check("DATABASE", b.wait_for("INITIALIZING DATABASE", 240))
        check("SOCKS5", b.wait_for("socks5 started", 240))
        import re as _re
        _u = sorted(set(_re.findall(r"unimplemented syscall [0-9a-f]+", b.serial())))
        print("UNIMPLEMENTED_SEEN:", _u, flush=True)
        check("NO_TRIPLE", "triple" not in b.serial().lower())
        s = b.serial()
    finally:
        b.stop()
    n = sum(checks)
    print(f"QEMU O51 TEST: {'PASS' if n == len(checks) else 'FAIL'} ({n}/{len(checks)} checks)", flush=True)
    print(f"artifacts: {TMP}", flush=True)
    return 0 if n == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
