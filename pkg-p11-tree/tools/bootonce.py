import subprocess, time, os, sys, socket
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = os.environ["LONGOS_QEMU_LOG_DIR"] + "/bootonce"
os.makedirs(TMP, exist_ok=True)
LOG = f"{TMP}/serial.log"
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", os.path.expanduser("~/workspace/.scratch-o61/fresh.img"), f"{TMP}/ext2-data.raw"])
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
        "-cpu", "max", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSDBG,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{TMP}/mon.sock,server=on,wait=off", "-no-reboot"]
p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
t0 = time.time()
try:
    while time.time() - t0 < 240:
        if os.path.exists(LOG):
            s = open(LOG, 'rb').read().decode('utf-8', errors='replace')
            if "READY: GPT/ext2 writable" in s:
                break
        time.sleep(0.5)
    time.sleep(2)
    s = open(LOG, 'rb').read().decode('utf-8', errors='replace')
    for line in s.splitlines():
        if "FSCK" in line:
            print(line)
finally:
    p.terminate()
