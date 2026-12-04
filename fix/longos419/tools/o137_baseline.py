#!/usr/bin/env python3
"""o137 baseline: boot the current build with a virtio-net NIC and
report what net_init finds. Usage: o137_baseline.py legacy|modern
  legacy: -device virtio-net-pci            (transitional, dev 0x1000)
  modern: -device virtio-net-pci,disable-legacy=on (dev 0x1041)
No typing: net_init prints the backend + DHCP result at boot."""
import os, subprocess, sys, time, socket
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import drives, TMP

MODE = sys.argv[1] if len(sys.argv) > 1 else "legacy"
NIC_ARGS = ["-device", "virtio-net-pci,netdev=n0"] if MODE == "legacy" else ["-device", "virtio-net-pci,disable-legacy=on,netdev=n0"]

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    log = f"{TMP}/serial-o137-{MODE}.log"
    sock = f"{TMP}/mon-o137-{MODE}.sock"
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-o137-{MODE}.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-o137-{MODE}.fd"]
    args += drives()
    args += NIC_ARGS + ["-netdev", "user,id=n0",
             "-display", "none", "-vga", "std", "-serial", f"file:{log}",
             "-monitor", f"unix:{sock},server=on,wait=off", "-no-reboot"]
    qemu_err = open(f"{TMP}/qemu-o137-{MODE}.stderr.log", "wb")
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=qemu_err)
    try:
        # monitor socket appears only once QEMU is up; retry briefly and
        # fail loudly (with QEMU's stderr) instead of a bare connect error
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
            with open(f"{TMP}/qemu-o137-{MODE}.stderr.log", "rb") as fh:
                print(fh.read().decode("utf-8", errors="replace"), flush=True)
            raise SystemExit(2)
        # wait for READY then give DHCP time to finish
        t0 = time.time()
        ready = False
        while time.time() - t0 < 240:
            try:
                with open(log, "rb") as fh:
                    txt = fh.read().decode("utf-8", errors="replace")
            except OSError:
                txt = ""
            if "[NVMe STORAGE] READY" in txt:
                ready = True
                break
            time.sleep(2)
        print("READY:", ready, flush=True)
        time.sleep(25)
        with open(log, "rb") as fh:
            txt = fh.read().decode("utf-8", errors="replace")
        for ln in txt.splitlines():
            if "[NET]" in ln or "[DHCP]" in ln or "dhcp" in ln.lower():
                print("SER:", ln.strip(), flush=True)
        print("O137-BASELINE", MODE, "NET-LINES-DONE", flush=True)
    finally:
        try:
            if s is not None:
                s.sendall(b"quit\n")
        except OSError:
            pass
        time.sleep(1)
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()

if __name__ == "__main__":
    main()
