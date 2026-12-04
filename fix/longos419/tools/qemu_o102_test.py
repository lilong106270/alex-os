#!/usr/bin/env python3
"""QEMU o102 probe (installer on a big target): install onto a 32 GiB
blank disk, then boot the installed disk standalone. Regression for
the 2026-11-01 NAS field failure: on a 32 GiB SATA target the guest
installer died with "install: FAIL - data format failed" while the
448 MiB harness target passed - ext2_format rejected volumes with
more than 128 block groups (16 GiB), because it built the whole GDT
in one 4 KiB buffer. The reader side already walks a multi-block
GDT; the formatter now writes one too."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o102-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self, drives, tag):
        self.log = f"{TMP}/serial-{tag}.log"
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "max", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd"]
        args += drives
        args += ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
                 "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
                 "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"]
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
            with open(self.log, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        km = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
              "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
              "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
              "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
              "&": "shift-7", "%": "shift-5", "@": "shift-2",
              ":": "shift-semicolon", "=": "equal", ";": "semicolon"}
        for ch in text:
            if ch in km: self.key(km[ch])
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def run_typed(self, text, marker, timeout):
        for _ in range(2):
            m = len(self.serial())
            self.type_text(text + "\n")
            if self.wait_for(marker, timeout, m):
                return True
        return False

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


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    with open(f"{TMP}/target.raw", "wb") as fh:
        fh.truncate(32 * 1024 * 1024 * 1024)   # sparse 32 GiB, like the NAS qcow2
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-drive", f"if=none,id=d2,format=raw,file={TMP}/target.raw",
        "-device", "nvme,serial=LONGOSO102,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "nvme-ns,drive=d2,bus=nv0,nsid=2",
    ], "i1")
    check("READY", b.wait_for("[NVMe STORAGE] READY", 240))
    m = len(b.serial())
    b.type_text("install 2 confirm\n")
    ok = b.wait_for("[INSTALL] PASS id=00000002", 1500, m)
    if not ok:
        s = b.serial()
        for frag in ("data format failed", "ESP format failed", "GPT write failed"):
            if frag in s:
                print(f"install error seen: {frag}", flush=True)
    check("INSTALL_PASS_32G", ok)
    b.stop()
    # standalone, mirroring make_install_img's proven pattern: a copy
    # of the target as the IDE boot drive (firmware boots its ESP) and
    # the target itself on NVMe (the kernel mounts its ext2 root).
    # Attaching the FAT32 seed disk here instead would win the root
    # mount and the check would test the live environment, not the
    # installed system.
    subprocess.check_call(["cp", f"{TMP}/target.raw", f"{TMP}/target-bootcopy.raw"])
    b2 = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/target-bootcopy.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/target.raw",
        "-device", "nvme,serial=LONGOSO102B,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ], "i2")
    check("STANDALONE_READY", b2.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 300))
    check("SLOT_STATE", b2.run_typed("update", "[UPDATE] status cur=A pend=-", 120))
    check("NO_TRIPLE", "triple" not in b2.serial().lower())
    b2.stop()
    print(f"O102 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
