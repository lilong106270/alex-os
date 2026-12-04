#!/usr/bin/env python3
"""QEMU O15 acceptance: files and executables past the old 256 KB cap.
Builds BIGAPP.ELF (~305 KB: small code + a 300,000-byte .incbin
payload inside a real PT_LOAD), serves it through the store catalog
with a correct SHA-256, installs it (streaming writes past 256 KB),
runs it (streaming ELF loader), then in ush copies it with the
chunked cp (vfs range writes past 256 KB) and runs the copy too.
The payload sum printed by the guest must match the host's."""
import hashlib, os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o15-", dir="/tmp")

# --- build BIGAPP.ELF ---
PAYLOAD_N = 300000
payload = bytes(((i * 31 + 7) & 0xFF) for i in range(PAYLOAD_N))
expected_sum = sum(payload)
open(os.path.join(TMP, "payload.bin"), "wb").write(payload)
with open(os.path.join(TMP, "payload.s"), "w") as fh:
    fh.write('.globl payload\n.globl payload_end\n'
             '.section .rodata.payload,"a"\npayload:\n'
             f'.incbin "{TMP}/payload.bin"\npayload_end:\n')
CFLAGS = ["--target=x86_64-unknown-none-elf", "-ffreestanding",
          "-fno-stack-protector", "-fno-builtin", "-mcmodel=large",
          "-mno-sse", "-mno-sse2", "-mno-mmx", "-Os"]
subprocess.check_call(["clang"] + CFLAGS + ["-c", os.path.join(HERE, "bigapp.c"),
                                            "-o", f"{TMP}/bigapp.o"])
subprocess.check_call(["clang"] + CFLAGS + ["-c", f"{TMP}/payload.s",
                                            "-o", f"{TMP}/payload.o"])
subprocess.check_call(["ld.lld", "-e", "_start", "--image-base=0x400000000000",
                       "-z", "max-page-size=4096", f"{TMP}/bigapp.o",
                       f"{TMP}/payload.o", "-o", f"{TMP}/BIGAPP.ELF"])
elf = open(f"{TMP}/BIGAPP.ELF", "rb").read()
assert len(elf) > 262144, len(elf)
sha = hashlib.sha256(elf).hexdigest()

WEB = os.path.join(TMP, "web")
os.makedirs(os.path.join(WEB, "apps"))
open(os.path.join(WEB, "apps", "BIGAPP.ELF"), "wb").write(elf)
with open(os.path.join(WEB, "catalog.txt"), "w") as fh:
    fh.write("# O15 test catalog\n")
    fh.write(f"BIGAPP|Big App|300 KB payload, self-checking|http://10.0.2.2:8123/apps/BIGAPP.ELF|{sha}\n")
srv = subprocess.Popen(["python3", "-m", "http.server", "8123", "--directory", WEB],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
LOG = f"{TMP}/serial.log"
SOCK = f"{TMP}/mon.sock"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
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

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout, since=0, count=1):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if serial()[since:].count(needle) >= count:
            return True
        time.sleep(0.4)
    return False


def key_of(ch):
    if ch == "\n": return "ret"
    if ch == " ": return "spc"
    if ch == "/": return "slash"
    if ch == ".": return "dot"
    if ch.isupper(): return "shift-" + ch.lower()
    return ch


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO15",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)
    pos = [640, 400]

    def click(x, y):
        mon.cmd(f"mouse_move {x - pos[0]} {y - pos[1]}", 0.35)
        pos[0], pos[1] = x, y
        mon.cmd("mouse_button 1", 0.3)
        mon.cmd("mouse_button 0", 0.6)

    def type_text(text):
        for ch in text:
            mon.key(key_of(ch))

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        m = len(serial())
        type_text("store\n")
        check("CATALOG_1", wait_for("[STORE] catalog apps=00000001", 40, m))
        time.sleep(1)
        m = len(serial())
        click(844, 174)                     # BIGAPP Install
        check("BIG_INSTALLED", wait_for("[STORE] installed BIGAPP", 240, m))
        check("BIG_SHA_OK", "sha256=ok" in serial()[m:])
        check("BIG_SIZE", f"bytes={len(elf):08X}" in serial()[m:])
        time.sleep(1)
        m = len(serial())
        click(844, 174)                     # now Run
        check("BIG_RUNS", wait_for("BIGAPP-OK", 60, m))
        check("PAYLOAD_SUM", f"BIGAPP size=300000 sum={expected_sum}" in serial()[m:])
        time.sleep(2)
        m = len(serial())
        type_text("ush\n")
        time.sleep(4)
        type_text("cp /BIGAPP.ELF /COPY.ELF\n")
        time.sleep(3)
        type_text("/COPY.ELF\n")
        check("COPY_RUNS", wait_for("BIGAPP-OK", 120, m, count=1))
        check("COPY_SUM", f"BIGAPP size=300000 sum={expected_sum}" in serial()[m:])
        type_text("exit\n")
        time.sleep(3)
        m = len(serial())
        type_text("storagetest\n")
        check("STORAGE_OK", wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        print(f"artifacts: {TMP}")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
        srv.terminate()
    ok = all(checks)
    print(f"QEMU O15 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
