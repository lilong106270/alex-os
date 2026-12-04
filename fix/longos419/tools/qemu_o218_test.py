#!/usr/bin/env python3
"""o218 acceptance: real-hardware probe report (`hwprobe` / `kbdstat`).

Two boots on the o142 topology (q35, NVMe root ext2, sdhci-pci):

  Boot A - sd-card present (ALEXSD42 fixture):
    1 READY       kernel reaches storage READY
    2 TRACE_OK    hwprobe serial shows sd#0 stage=16/16 out=OK-registered
    3 TRACE_CAPS  caps/base/ver/present line + cmd8 ok=1 + acmd41 rounds>=1
                  + cmd1 rounds=0 + blocks=131072 (64 MiB SDSC)
    4 AML_SCAN    touchpad section present with a verdict line
    5 KBDSTAT     kbdstat answers ([KBDSTAT] irq1= in diag builds -
                  requires O218_EXPECT_DIAG=1 - else [KBDSTAT] unavailable);
                  in diag mode also `kbdstat 0` -> [KBDSTAT] cleared and the
                  hwprobe keyboard line carries ps2bytes=

  Boot B - sdhci-pci with NO sd-card device:
    6 NOCARD      hwprobe shows out=FAIL-nocard and the boot log has
                  "[SDHCI] no card inserted"
    7 NO_CRASH    system still reaches READY and answers hwprobe

The probe code is passive recording + on-demand print; this harness is
its QEMU-side proof (the CMD1/eMMC cells are real-hardware only).
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o218-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
DIAG = os.environ.get("O218_EXPECT_DIAG") == "1"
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

def boot(tag, with_card):
    log = f"{TMP}/serial-{tag}.log"
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot-{tag}.raw"])
    r = subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                        "--out", f"{TMP}/ext2-{tag}.raw", "--size-mb", "1024"])
    if r.returncode != 0:
        raise RuntimeError("ext2 disk build failed")
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot-{tag}.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-{tag}.raw",
            "-device", "nvme,serial=LONGOSO218,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "sdhci-pci"]
    if with_card:
        sdimg = f"{TMP}/sd-{tag}.img"
        with open(sdimg, "wb") as fh:
            fh.truncate(64 * 1024 * 1024)
            fh.seek(0)
            fh.write(b"ALEXSD42")
            fh.seek(100 * 512)
            fh.write(bytes(((i * 7 + 3) & 0xFF) for i in range(512)))
        args += ["-drive", f"if=none,id=sddrv,format=raw,file={sdimg}",
                 "-device", "sd-card,drive=sddrv"]
    args += ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
             "-display", "none", "-vga", "std", "-serial", f"file:{log}",
             "-monitor", f"unix:{TMP}/mon-{tag}.sock,server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu-{tag}.stderr.log", "wb"))
    def serial():
        try:
            with open(log, "rb") as fh:
                return fh.read().decode(errors="replace")
        except OSError:
            return ""
    return p, serial, f"{TMP}/mon-{tag}.sock"

def wait_for(serial, needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial():
            return True
        time.sleep(0.5)
    return needle in serial()

def run_hwprobe(hmp, serial):
    """Type hwprobe, return the [HWP] text that follows."""
    before = len(serial())
    type_text(hmp, "hwprobe\n")
    ok = wait_for(serial, "[HWP] touchpad verdict:", 60)
    return ok, serial()[before:]

def main():
    total = 7
    # ---- Boot A: card present ----
    p, serial, sock = boot("a", True)
    try:
        ready = wait_for(serial, "[NVMe STORAGE] READY", 480)
        check("READY", ready)
        time.sleep(3)
        hmp = HMP(sock)
        ok, seg = run_hwprobe(hmp, serial)
        m = re.search(r"\[HWP\] sd#0 .*stage=16/16 out=OK-registered", seg)
        check("TRACE_OK", bool(ok and m))
        caps = re.search(r"\[HWP\]   caps=[0-9a-f]{8}/[0-9a-f]{8} base=\d+MHz ver=[0-9a-f]{4} present=[0-9a-f]{8}", seg)
        sdpath = re.search(r"\[HWP\]   cmd8 ok=1 r7=[0-9a-f]{8} acmd41 rounds=([1-9][0-9]*) ocr=[0-9a-f]{8}", seg)
        blocks = "[HWP]   cmd1 rounds=0 blocks=131072" in seg
        check("TRACE_CAPS", bool(caps and sdpath and blocks))
        check("AML_SCAN", "[HWP] aml tables=" in seg and "[HWP] touchpad verdict:" in seg)
        # kbdstat
        before = len(serial())
        type_text(hmp, "kbdstat\n")
        if DIAG:
            good = wait_for(serial, "[KBDSTAT] irq1=", 30)
            seg2 = serial()[before:]
            hw_kbd = "ps2bytes=" in seg  # hwprobe keyboard line in diag build
            before = len(serial())
            type_text(hmp, "kbdstat 0\n")
            cleared = wait_for(serial, "[KBDSTAT] cleared", 30)
            check("KBDSTAT", bool(good and hw_kbd and cleared))
        else:
            good = wait_for(serial, "[KBDSTAT] unavailable", 30)
            check("KBDSTAT", bool(good))
        hmp.close()
    finally:
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    # ---- Boot B: no card ----
    p, serial, sock = boot("b", False)
    try:
        ready = wait_for(serial, "[NVMe STORAGE] READY", 480)
        time.sleep(3)
        hmp = HMP(sock)
        ok, seg = run_hwprobe(hmp, serial)
        nocard = "out=FAIL-nocard" in seg and "[SDHCI] no card inserted" in serial()
        check("NOCARD", bool(ok and nocard))
        check("NO_CRASH", bool(ready and ok))
        hmp.close()
    finally:
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    npass = sum(1 for _, ok in CHECKS if ok)
    print(f"RESULT: {npass}/{total} PASS", flush=True)
    print("LOGS:", TMP, flush=True)
    return 0 if npass == total else 1

if __name__ == "__main__":
    sys.exit(main())
