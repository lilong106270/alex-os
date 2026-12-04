#!/usr/bin/env python3
"""QEMU O36-7 acceptance, part 3: port 9100 backend.
A Python TCP fixture (port 9100) captures the guest's raw PCL job and
compares it byte-for-byte against the PCL reference.
Guest command: print9100 10.0.2.2
"""
import socket, subprocess, time, os, shutil, threading

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/longos419-o36i-run"
shutil.rmtree(TMP, ignore_errors=True)
os.makedirs(TMP)
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"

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

result = {}
def fixture():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", 9100)); srv.listen(1)
    conn, _ = srv.accept()
    data = b""
    while len(data) < len(REF):
        chunk = conn.recv(65536)
        if not chunk: break
        data += chunk
    result["data"] = data
    conn.close(); srv.close()
threading.Thread(target=fixture, daemon=True).start()

p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
    "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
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
    type_text("print9100 10.0.2.2")
    check("9100_MARKER", wait_for("[PRINT] 9100 bytes=", 90))
    time.sleep(1.0)
    got = result.get("data", b"")
    check("9100_BYTES", got == REF)
    if got != REF:
        print(f"  got {len(got)} bytes, want {len(REF)}", flush=True)
    print(f"QEMU O36I TEST: {'PASS' if all(checks) else 'FAIL'} ({sum(checks)}/{len(checks)} checks)", flush=True)
finally:
    p.terminate()
