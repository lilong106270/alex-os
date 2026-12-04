#!/usr/bin/env python3
"""QEMU O55 acceptance: install onto a physical-style disk layout.

Simulates the real-machine flow end to end:
  Phase 0: produce the install media with the installer itself
           (standard boot + blank disk -> `install <id> confirm`).
           The result is a self-contained bootable system disk
           (GPT: ESP + data), i.e. exactly what gets written to a
           USB stick for a real PC.
  Phase A: boot FROM the media attached as USB storage (xHCI),
           with one blank AHCI SATA disk inside the "machine".
           The media's own disk must be listed as system=1 and be
           refused as a target; installing to the AHCI disk must
           PASS with the installer's byte-level self-verification.
  Phase B: boot the freshly installed AHCI disk standalone (no
           media attached): firmware loads its ESP, the kernel
           mounts its data partition writable, storagetest PASS.
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o55-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self, tag, drives):
        self.tag = tag
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "qemu64", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd"]
        args += drives
        args += ([] if os.environ.get("O55_NONET") else
                 ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0"]) + [
                 "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
                 "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"]
        sf = subprocess.DEVNULL
        if os.environ.get("O55_ERR"):
            sf = open(f"{TMP}/qemu-err-{tag}.log", "wb")
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=sf)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 90      # TCG host under load: socket can lag
        while True:
            try:
                self.s.connect(self.sock)
                break
            except OSError:
                if self.p.poll() is not None:
                    raise RuntimeError(f"qemu exited rc={self.p.returncode} before monitor socket (stderr log used when O55_ERR set)")
                if time.time() > deadline:
                    raise RuntimeError(f"monitor socket never appeared: {self.sock} (qemu rc={self.p.poll()})")
                time.sleep(0.2)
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
            elif ch == "-": self.key("minus")
            elif ch == "_": self.key("shift-minus")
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


def parse_disks(serial_text):
    """[(id, sectors, is_system)] from the `install` listing."""
    out = []
    for m in re.finditer(r"\[INSTALL\] disk id=([0-9A-Fa-f]+) sectors=([0-9A-Fa-f]+) system=([01])", serial_text):
        out.append((int(m.group(1), 16), int(m.group(2), 16), m.group(3) == "1"))
    return out


MEDIA_SECS = 448 * 2048      # 448 MiB in 512-byte sectors
TARGET_SECS = 320 * 2048     # 320 MiB


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    with open(f"{TMP}/media.raw", "wb") as f:
        f.truncate(448 * 1024 * 1024)
    with open(f"{TMP}/target.raw", "wb") as f:
        f.truncate(320 * 1024 * 1024)

    # ---------- Phase 0: produce the install media ----------
    b = Boot("0", [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-drive", f"if=none,id=d2,format=raw,file={TMP}/media.raw",
        "-device", "nvme,serial=LONGOSO55,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "nvme-ns,drive=d2,bus=nv0,nsid=2",
    ])
    try:
        check("P0_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        check("P0_SELFIMG", b.wait_for("[SELFIMG] captured", 30))
        m = len(b.serial())
        b.type_text("install\n")
        ok = b.wait_for("[INSTALL] disk id=", 40, m)
        disks = parse_disks(b.serial()[m:]) if ok else []
        tgt = [d for d in disks if not d[2] and d[1] == MEDIA_SECS]
        check("P0_LIST", ok and len(tgt) == 1)
        if tgt:
            mid = tgt[0][0]
            m = len(b.serial())
            b.type_text(f"install {mid} confirm\n")
            check("P0_INSTALL_PASS", b.wait_for(f"[INSTALL] PASS id={mid:08X}", 180, m))
    finally:
        b.stop()

    # ---------- Phase A: boot the media from USB, install to AHCI ----------
    b = Boot("A", [
        "-device", "qemu-xhci,id=xhci",
        "-drive", f"if=none,id=usb1,format=raw,file={TMP}/media.raw",
        "-device", "usb-storage,drive=usb1,bus=xhci.0,bootindex=0",
        "-device", "ahci,id=ahci0",
        "-drive", f"if=none,id=hd1,format=raw,file={TMP}/target.raw",
        "-device", "ide-hd,drive=hd1,bus=ahci0.0,bootindex=1",
    ])
    try:
        check("PA_READY", b.wait_for("[NVMe STORAGE] READY", 240))
        check("PA_SELFIMG", b.wait_for("[SELFIMG] captured", 30))
        check("PA_BLOCKS", b.wait_for("[BLOCK] count=00000002", 30))
        m = len(b.serial())
        b.type_text("install\n")
        ok = b.wait_for("[INSTALL] disk id=", 40, m)
        disks = parse_disks(b.serial()[m:]) if ok else []
        sysd = [d for d in disks if d[2]]
        tgt = [d for d in disks if not d[2] and d[1] == TARGET_SECS]
        check("PA_LIST", ok and len(sysd) == 1 and len(tgt) == 1)
        if sysd:
            sid = sysd[0][0]
            m = len(b.serial())
            b.type_text(f"install {sid} confirm\n")
            check("PA_REFUSE_SYSTEM", b.wait_for("[INSTALL] FAIL refused: that is the running system disk", 60, m))
        if tgt:
            tid = tgt[0][0]
            m = len(b.serial())
            b.type_text(f"install {tid} confirm\n")
            check("PA_INSTALL_PASS", b.wait_for(f"[INSTALL] PASS id={tid:08X}", 240, m))
        check("PA_NO_TRIPLE", "triple" not in b.serial().lower())
        with open(f"{TMP}/serial-phaseA.log", "w") as fh:
            fh.write(b.serial())
    finally:
        b.stop()

    # ---------- Phase B: boot the installed AHCI disk standalone ----------
    b = Boot("B", [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/target.raw",
    ])
    try:
        check("PB_READY", b.wait_for("[NVMe STORAGE] READY: GPT/exFAT writable", 240))
        check("PB_SELFIMG", b.wait_for("[SELFIMG] captured", 30))
        m = len(b.serial())
        b.type_text("storagetest\n")
        check("PB_STORAGETEST", b.wait_for("[NVMe STORAGE TEST] PASS", 120, m))
        check("PB_NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()

    print(f"O55 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
