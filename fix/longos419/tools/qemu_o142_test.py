#!/usr/bin/env python3
"""o142 acceptance: SDHCI (PCI 08/05) + SD card, PIO data path.

Boot topology mirrors o140 (q35, NVMe root ext2) plus:
  -device sdhci-pci + -device sd-card,drive=sd0
backed by a 64 MiB raw image whose LBA0 carries the magic "ALEXSD42"
and whose LBA100 carries the pattern b[i] = (i*7+3) & 0xff.

Checks (5):
  1 READY      kernel reaches storage READY
  2 SDHCI_CARD "[SDHCI] card " boot line present (SDSC/SDHC/MMC)
  3 CAPACITY   blocks= in that line == 131072 (64 MiB / 512)
  4 SDTEST     ush `sdtest`: magic + pattern read, write/readback at
               LBA200 -> "[SDHCI TEST] PASS"
  5 NO_ERROR   no "[SDHCI] FAIL" anywhere in the serial log
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o142-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
CHECKS = []

def check(name, ok):
    CHECKS.append((name, ok))
    print(f"[{'PASS' if ok else 'FAIL'}] {name}", flush=True)

def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode(errors="replace")
    except OSError:
        return ""

class HMP:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(50):
            try:
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.2)
        else:
            raise RuntimeError("cannot connect to monitor")
        self.s.settimeout(2)
        self._drain()
    def _drain(self):
        try:
            while self.s.recv(65536):
                pass
        except OSError:
            pass
    def cmd(self, line):
        self.s.sendall(line.encode() + b"\n")
        time.sleep(0.4)
        self._drain()
    def close(self):
        try:
            self.s.sendall(b"quit\n")
        except OSError:
            pass
        self.s.close()

def type_text(hmp, text):
    for ch in text:
        if ch == "\n":
            hmp.cmd("sendkey ret")
        elif ch == " ":
            hmp.cmd("sendkey spc")
        else:
            hmp.cmd(f"sendkey {ch}")
        time.sleep(0.12)

def main():
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"])
    r = subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                        "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    if r.returncode != 0:
        print("RESULT: 0/5 PASS (disk build failed)", flush=True)
        return 1
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    # SD card image: 64 MiB, magic at LBA0, pattern at LBA100
    sdimg = f"{TMP}/sd.img"
    with open(sdimg, "wb") as fh:
        fh.truncate(64 * 1024 * 1024)
        fh.seek(0)
        fh.write(b"ALEXSD42")
        fh.seek(100 * 512)
        fh.write(bytes(((i * 7 + 3) & 0xFF) for i in range(512)))
    sock = f"{TMP}/mon.sock"
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSO142,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-drive", f"if=none,id=sddrv,format=raw,file={sdimg}",
            "-device", "sdhci-pci",
            "-device", "sd-card,drive=sddrv",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
    try:
        t0 = time.time()
        ready = False
        while time.time() - t0 < 480:
            if "[NVMe STORAGE] READY" in serial():
                ready = True
                break
            time.sleep(0.5)
        check("READY", ready)
        time.sleep(3)
        s = serial()
        m = re.search(r"\[SDHCI\] card (SDSC|SDHC|MMC) rca=([0-9A-Fa-f]+) "
                      r"blocks=([0-9A-Fa-f]+)", s)
        check("SDHCI_CARD", m is not None)
        check("CAPACITY", bool(m) and int(m.group(3), 16) == 131072)

        hmp = HMP(sock)
        ok = False
        for _attempt in range(3):
            type_text(hmp, "sdtest\n")
            t0 = time.time()
            while time.time() - t0 < 40:
                if "[SDHCI TEST] PASS" in serial():
                    ok = True
                    break
                if "[SDHCI TEST] FAIL" in serial():
                    break
                time.sleep(0.5)
            if ok or "[SDHCI TEST] FAIL" in serial():
                break
        check("SDTEST", ok)
        check("NO_ERROR", "[SDHCI] FAIL" not in serial())
        hmp.close()
    finally:
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    npass = sum(1 for _, ok in CHECKS if ok)
    print(f"RESULT: {npass}/5 PASS", flush=True)
    print("LOGS:", TMP, flush=True)
    return 0 if npass == 5 else 1

if __name__ == "__main__":
    sys.exit(main())
