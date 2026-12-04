#!/usr/bin/env python3
"""o159 diag: boot-only probe. Boots with virtio-gpu-gl-pci under
Xvfb+llvmpipe, waits up to 300 s for the VGPU diag lines or READY,
prints the VGPU lines found, then quits. No unlock, no GHELLO."""
import os, shutil, socket, subprocess, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o159-diag-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"

xvfb = subprocess.Popen(["Xvfb", ":99", "-screen", "0", "1280x800x24"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    for _ in range(20):
        if os.path.exists("/tmp/.X11-unix/X99"):
            break
        time.sleep(0.25)
    env = dict(os.environ)
    env["DISPLAY"] = ":99"
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    env["LONGOS_QEMU_LOG_DIR"] = BASE
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL, env=env)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL, env=env)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO159,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-gpu-gl-pci",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
        "-display", "gtk,gl=on", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=open(f"{BASE}/qemu-stderr.log", "w"), env=env)
    try:
        t0 = time.time()
        while time.time() - t0 < 300:
            try:
                with open(LOG, "rb") as fh:
                    s = fh.read().decode("utf-8", errors="replace")
            except OSError:
                s = ""
            if "[VGPU] diag:" in s or "[VIRGL]" in s or "[NVMe STORAGE] READY" in s:
                break
            time.sleep(2)
        try:
            with open(LOG, "rb") as fh:
                s = fh.read().decode("utf-8", errors="replace")
        except OSError:
            s = ""
        for line in s.splitlines():
            if "VGPU" in line or "VIRGL" in line or "READY" in line:
                print(line, flush=True)
        print("DIAG-DONE", flush=True)
    finally:
        p.terminate()
        time.sleep(1)
finally:
    xvfb.terminate()
