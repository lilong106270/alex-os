#!/usr/bin/env python3
"""o138 baseline: boot the current build with three virtio-input devices
attached and report what the guest does with them. QEMU 8.2 offers
virtio-keyboard/mouse/tablet-pci only as modern 0x1052 (no transitional
0x1012 exists), so there is no legacy mode to baseline.

Usage: LONGOS_QEMU_LOG_DIR=... python3 tools/o138_baseline.py
No typing: input_init (once it exists) will print its findings at boot.
"""
import os, subprocess, sys, time, socket
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import drives, TMP

INPUT_ARGS = ["-device", "virtio-keyboard-pci,id=vkb0",
              "-device", "virtio-mouse-pci,id=vms0",
              "-device", "virtio-tablet-pci,id=vtab0"]

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    log = f"{TMP}/serial-o138.log"
    sock = f"{TMP}/mon-o138.sock"
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-o138.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-o138.fd"]
    args += drives()
    args += INPUT_ARGS + [
             "-display", "none", "-vga", "std", "-serial", f"file:{log}",
             "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    qemu_err = open(f"{TMP}/qemu-o138.stderr.log", "wb")
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=qemu_err)
    try:
        s = None
        for _ in range(20):
            if p.poll() is not None:
                break
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(sock)
                break
            except OSError:
                s.close()
                s = None
                time.sleep(0.5)
        if s is None:
            print("QEMU-EXITED-EARLY rc=", p.poll(), flush=True)
            qemu_err.flush()
            with open(f"{TMP}/qemu-o138.stderr.log", "rb") as fh:
                print(fh.read().decode("utf-8", errors="replace"), flush=True)
            raise SystemExit(2)
        t0 = time.time()
        ready = False
        while time.time() - t0 < 240:
            try:
                with open(log, "rb") as fh:
                    if b"[NVMe STORAGE] READY" in fh.read():
                        ready = True
                        break
            except OSError:
                pass
            time.sleep(0.5)
        print("READY:", ready, flush=True)
        time.sleep(5)
        with open(log, "rb") as fh:
            txt = fh.read().decode("utf-8", errors="replace")
        hits = [l for l in txt.splitlines() if "INPUT" in l or "VINPUT" in l or "virtio" in l.lower()]
        print("INPUT-LINES:", hits if hits else "(none)", flush=True)
        print("O138-BASELINE DONE", flush=True)
    finally:
        try:
            s.sendall(b"quit\n")
        except Exception:
            pass
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()

if __name__ == "__main__":
    main()
