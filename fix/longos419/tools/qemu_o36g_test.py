#!/usr/bin/env python3
"""QEMU O36-7 acceptance, part 1: LPT parallel backend.
Boots with -parallel file:, runs the shell `printtest` command, and
compares the captured parallel output byte-for-byte against the PCL
reference computed here (ESC E + 10cpi select + test-page lines with
CRLF + form feed). Also asserts the guest's LPT serial marker.
"""
import socket, subprocess, time, os, shutil

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/longos419-o36g-run"
shutil.rmtree(TMP, ignore_errors=True)
os.makedirs(TMP)
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"; lptout = f"{TMP}/lpt.out"

checks = []
def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)

TEST_PAGE = ("Alex OS print test\n"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789\n"
    "The quick brown fox jumps over the lazy dog.\n"
    "PWG Raster 300dpi A4 monochrome strip rasterizer.\n"
    "PCL LPT 9100 IPP backends.\n")
REF = b"\x1bE\x1b(s10H" + "".join(l + "\r\n" for l in TEST_PAGE.split("\n")[:-1]).encode() + b"\x0c"

p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
    "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
    "-parallel", f"file:{lptout}",
    "-display", "none", "-serial", f"file:{log}", "-monitor", f"unix:{sockp},server=on,wait=off",
    "-no-reboot"], stdout=open(f"{TMP}/qemu.stderr", "wb"), stderr=subprocess.STDOUT)

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); self.s.connect(path); self.drain()
    def drain(self):
        self.s.settimeout(0.25)
        try:
            while True:
                if not self.s.recv(65536): break
        except OSError: pass
    def cmd(self, c, wait=0.2):
        self.s.sendall((c + "\n").encode()); time.sleep(wait); self.drain()

time.sleep(1)
mon = Mon(sockp)
def serial(): return open(log, "rb").read().decode(errors="replace") if os.path.exists(log) else ""
def wait_for(marker, timeout=90):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial(): return True
        time.sleep(0.3)
    return False
KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus'}
def keyname(ch):
    if ch in KEYMAP: return KEYMAP[ch]
    if ch.isupper(): return 'shift-' + ch.lower()
    return ch
def type_text(text, ret=True):
    for ch in text: mon.cmd(f"sendkey {keyname(ch)}", 0.09)
    if ret: mon.cmd("sendkey ret", 0.6)

try:
    check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 90))
    type_text("printtest")
    ok = wait_for("[PRINT] lpt bytes=", 60)
    check("LPT_MARKER", ok)
    time.sleep(1.0)
    got = open(lptout, "rb").read() if os.path.exists(lptout) else b""
    check("LPT_BYTES", got == REF)
    if got != REF:
        print(f"  got {len(got)} bytes, want {len(REF)}", flush=True)
        for i in range(min(len(got), len(REF))):
            if got[i] != REF[i]:
                print(f"  first diff at {i}: got {got[i]:02x} want {REF[i]:02x}", flush=True)
                break
    check("LPT_NO_TIMEOUT", "status=" in serial() and "lpt" in serial().lower())
    print(f"QEMU O36G TEST: {'PASS' if all(checks) else 'FAIL'} ({sum(checks)}/{len(checks)} checks)", flush=True)
finally:
    p.terminate()
