#!/usr/bin/env python3
"""o221 acceptance: touchpad batch QEMU-side proof (`tpinfo`).

QEMU has no Atmel maXTouch and no Intel DesignWare I2C (8086:22C1),
so this harness proves the parts that CAN be proven without the real
hardware (the maXTouch wire behaviour itself is round-2 real-HW):

  1 READY          kernel reaches storage READY with the touchpad
                   code linked in and touchpad_init() in the boot path
  2 TP_BOOT_ABSENT boot log carries the graceful absence line
                   "[TP] no touchpad located (walker)" - QEMU's DSDT
                   has no ATML/CID touchpad device
  3 TPINFO_CMD     `tpinfo` answers: walker section header + a
                   per-table [AMLW] verdict line on serial
  4 TPINFO_GRACE   tpinfo reports the missing pieces gracefully:
                   no PCI DW controller, i2c base=0 src=none,
                   maXTouch "not probed" (no crash, no hang)
  5 INPUT_OK       shell still answers afterwards (hwprobe verdict)
                   - the input/shell path did not regress

Topology mirrors o218 (q35, NVMe root ext2). One boot.
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o221-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
CHECKS = []

def check(name, ok):
    CHECKS.append((name, ok))
    print(f"[{'PASS' if ok else 'FAIL'}] {name}", flush=True)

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

def boot():
    log = f"{TMP}/serial.log"
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"])
    r = subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                        "--out", f"{TMP}/ext2.raw", "--size-mb", "1024"])
    if r.returncode != 0:
        raise RuntimeError("ext2 disk build failed")
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2.raw",
            "-device", "nvme,serial=LONGOSO221,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-display", "none", "-vga", "std", "-serial", f"file:{log}",
            "-monitor", f"unix:{TMP}/mon.sock,server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu.stderr.log", "wb"))
    def serial():
        try:
            with open(log, "rb") as fh:
                return fh.read().decode(errors="replace")
        except OSError:
            return ""
    return p, serial, f"{TMP}/mon.sock"

def wait_for(serial, needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial():
            return True
        time.sleep(0.5)
    return needle in serial()

def main():
    total = 5
    p, serial, sock = boot()
    try:
        ready = wait_for(serial, "[NVMe STORAGE] READY", 480)
        check("READY", ready)
        check("TP_BOOT_ABSENT", "[TP] no touchpad located (walker)" in serial())
        time.sleep(3)
        hmp = HMP(sock)
        before = len(serial())
        type_text(hmp, "tpinfo\n")
        ok = wait_for(serial, "[TP] mxt:", 60)
        seg = serial()[before:]
        check("TPINFO_CMD", bool(ok and "--- tpinfo: AML walker ---" in seg
                                 and re.search(r"\[AMLW\] table=\d+", seg)))
        check("TPINFO_GRACE", bool("[TP] pci dw: none" in seg
                                   and "src=none" in seg
                                   and "[TP] mxt: not probed" in seg))
        before = len(serial())
        type_text(hmp, "hwprobe\n")
        ok2 = wait_for(serial, "[HWP] touchpad verdict:", 60)
        check("INPUT_OK", bool(ok2 and len(serial()) > before))
        hmp.close()
    finally:
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    npass = sum(1 for _, ok in CHECKS if ok)
    print(f"RESULT: {npass}/{total} PASS", flush=True)
    print("LOGS:", TMP, flush=True)

if __name__ == "__main__":
    main()
