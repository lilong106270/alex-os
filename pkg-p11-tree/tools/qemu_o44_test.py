#!/usr/bin/env python3
"""QEMU O44 acceptance: Linux-process TCP sockets (step 1 of the Geph
direct-connection work). The guest runs the embedded freestanding
`lxsock` program, which opens TWO simultaneous TCP connections to host
echo fixtures (10.0.2.2:7777 / :7778), sends on both before receiving,
receives in reverse order (proves per-connection demux in net.c's new
slot table), and also exercises write()/read() on a socket fd.
Exit codes from the program identify the failing step."""
import os, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o44-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
for _n in ("usb-xhci.raw", "usb-ehci.raw"):
    with open(f"{TMP}/{_n}", "wb") as _f:
        _f.truncate(64 * 1024 * 1024)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


# ---------------- echo fixtures ----------------
received = {7777: b"", 7778: b""}
def echo_server(port):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", port))
    srv.listen(4)
    srv.settimeout(240)
    try:
        conn, _ = srv.accept()
        conn.settimeout(240)
        while True:
            data = conn.recv(4096)
            if not data:
                break
            received[port] += data
            conn.sendall(data)
    except OSError:
        pass
    finally:
        srv.close()

threads = []
for _p in (7777, 7778):
    t = threading.Thread(target=echo_server, args=(_p,), daemon=True)
    t.start()
    threads.append(t)
time.sleep(0.5)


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
            "-device", "nvme,drive=d1,serial=LONGOSO44",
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
        b.type_text("lxsock\n")
        check("LXSOCK_START", b.wait_for("LXSOCK START", 60))
        check("LXSOCK_OK", b.wait_for("LXSOCK OK", 120))
        check("RUN_RC0", b.wait_for("[LX] run rc=00000000 code=00000000", 30))
    finally:
        b.stop()
    time.sleep(1)
    check("FIXTURE_7777", received[7777] == b"PING123W789")
    check("FIXTURE_7778", received[7778] == b"PING456")
    n = sum(checks)
    print(f"QEMU O44 TEST: {'PASS' if n == len(checks) else 'FAIL'} ({n}/{len(checks)} checks)", flush=True)
    print(f"artifacts: {TMP}", flush=True)
    return 0 if n == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
