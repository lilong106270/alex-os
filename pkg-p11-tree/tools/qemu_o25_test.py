#!/usr/bin/env python3
"""QEMU O25 acceptance: essential-driver fill-in.
Boot A: Intel e1000 NIC instead of the RTL8139 - the stack must
        come up on the e1000 backend and a store install (ARP +
        TCP + HTTP) must complete over it.
Boot B: data volume on a PATA IDE disk instead of NVMe - the IDE
        driver must register a block device the FS mounts RW.
Boot C: data volume on virtio-blk - same storage checks.
Boot D: virtio-net NIC - store install over the virtio backend.
Each boot also runs storagetest as the end-to-end storage proof."""
import http.server, os, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o25-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Boot:
    def __init__(self, tag, extra_devices):
        self.tag = tag
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw"]
        args += extra_devices
        args += ["-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
                 "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"]
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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


def make_data_disk(tag):
    path = f"{TMP}/data-{tag}.raw"
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", path], stdout=subprocess.DEVNULL)
    return path


def store_install_flow(b, prefix):
    """Open the store over whatever NIC the boot has, install the
    single unsigned catalog app, then run storagetest."""
    m = len(b.serial())
    b.type_text("store\n")
    check(prefix + "_CATALOG", b.wait_for("[STORE] catalog apps=00000001", 60, m))
    time.sleep(1)
    m = len(b.serial())
    b.click(844, 174)                        # the app's Install button
    check(prefix + "_INSTALL", b.wait_for("[STORE] installed NOSIG", 180, m)
          and "sig=none" in b.serial()[m:])
    time.sleep(1)
    m = len(b.serial())
    b.type_text("storagetest\n")
    check(prefix + "_STORAGE", b.wait_for("[NVMe STORAGE TEST] PASS", 60, m))


def main():
    clock = open(os.path.join(ROOT, "build", "CLOCK.ELF"), "rb").read()
    http_dir = f"{TMP}/http"
    os.mkdir(http_dir)
    open(f"{http_dir}/nosig.pkg", "wb").write(clock)
    open(f"{http_dir}/catalog.txt", "w").write(
        "NOSIG|Plain Clock|No checksum, no signature|http://10.0.2.2:8123/nosig.pkg\n")
    handler = lambda *a, **k: http.server.SimpleHTTPRequestHandler(*a, directory=http_dir, **k)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 8123), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        # ---- Boot A: e1000 NIC + NVMe data disk ----
        data = make_data_disk("a")
        b = Boot("a", ["-drive", f"if=none,id=d1,format=raw,file={data}",
                       "-device", "nvme,drive=d1,serial=LONGOSO25A",
                       "-device", "e1000,netdev=n0", "-netdev", "user,id=n0"])
        try:
            check("A_READY", b.wait_for("[NVMe STORAGE] READY", 180))
            check("A_E1000_UP", "[NET] e1000" in b.serial())
            check("A_NO_FALLBACK", "[NET] no supported NIC" not in b.serial())
            time.sleep(2)
            store_install_flow(b, "A")
        finally:
            b.stop()

        # ---- Boot B: PATA IDE data disk (piix3-ide) + RTL8139 ----
        # q35's if=ide sits on the ICH9 AHCI, so a real PATA
        # controller is added explicitly; the data disk hangs off
        # its secondary channel.
        data = make_data_disk("b")
        b = Boot("b", ["-device", "piix3-ide,id=pide",
                       "-drive", f"if=none,id=dd,format=raw,file={data}",
                       "-device", "ide-hd,drive=dd,bus=pide.1,unit=0",
                       "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0"])
        try:
            check("B_READY", b.wait_for("[NVMe STORAGE] READY", 180))
            check("B_IDE_UP", "[IDE INIT] PASS" in b.serial())
            time.sleep(2)
            m = len(b.serial())
            b.type_text("storagetest\n")
            check("B_STORAGE", b.wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        finally:
            b.stop()

        # ---- Boot C: virtio-blk data disk + RTL8139 ----
        data = make_data_disk("c")
        b = Boot("c", ["-drive", f"if=none,id=vd,format=raw,file={data}",
                       "-device", "virtio-blk-pci,drive=vd",
                       "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0"])
        try:
            check("C_READY", b.wait_for("[NVMe STORAGE] READY", 180))
            check("C_VBLK_UP", "[VIRTIO-BLK INIT] PASS" in b.serial())
            time.sleep(2)
            m = len(b.serial())
            b.type_text("storagetest\n")
            check("C_STORAGE", b.wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        finally:
            b.stop()

        # ---- Boot D: virtio-net NIC + NVMe data disk ----
        data = make_data_disk("d")
        b = Boot("d", ["-drive", f"if=none,id=d1,format=raw,file={data}",
                       "-device", "nvme,drive=d1,serial=LONGOSO25D",
                       "-device", "virtio-net-pci,netdev=n0", "-netdev", "user,id=n0"])
        try:
            check("D_READY", b.wait_for("[NVMe STORAGE] READY", 180))
            check("D_VNET_UP", "[NET] virtio-net" in b.serial())
            check("D_NO_FALLBACK", "[NET] no supported NIC" not in b.serial())
            time.sleep(2)
            store_install_flow(b, "D")
        finally:
            b.stop()
        print(f"artifacts: {TMP}")
    finally:
        srv.shutdown()
    ok = all(checks)
    print(f"QEMU O25 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
