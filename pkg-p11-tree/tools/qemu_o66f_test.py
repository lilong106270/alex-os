#!/usr/bin/env python3
"""o66e: sequential vs concurrent fork+exec of toybox, one boot."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
os.environ["ANDROID_DISK_FE2"] = "1"
from qemu_o66_test import Boot, TMP  # noqa: E402

ROOT = os.path.dirname(HERE)


def main():
    tree = os.environ.get("ANDROID_TREE", os.path.expanduser("~/workspace/.scratch-a2/bionic"))
    subprocess.check_call(["musl-gcc", "-static", "-O2", "-o",
                           os.path.join(tree, "system/bin/forkexec2"),
                           os.path.join(HERE, "forkexec2.c")])
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_android_disk.py"),
                           "--root", tree, "--out", f"{TMP}/android-data.raw"])
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/android-data.raw",
        "-device", "nvme,serial=LONGOSO60,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        print("MOUNTED:", b.wait_for("[NVMe STORAGE] READY: GPT/FAT32/WAL writable", 180), flush=True)
        time.sleep(30)
        m = len(b.serial())
        b.type_text("lxrun /system/bin/forkexec2 parnx 4\n")
        print("NX-DONE:", b.wait_for("FE2-DONE", 600, m), flush=True)
        m2 = len(b.serial())
        b.type_text("lxrun /system/bin/forkexec2 parmusl 4\n")
        print("MUSL-DONE:", b.wait_for("FE2-DONE", 600, m2), flush=True)
        ser = b.serial()
        import re
        print("argc:", re.findall(r"FE2-ARGC (\d+)", ser), flush=True)
        print("one:", re.findall(r"FE2-ONE \d+ st=([0-9a-f]+)", ser), flush=True)
        print("two:", re.findall(r"FE2-TWO \d+ sa=([0-9a-f]+) sb=([0-9a-f]+)", ser), flush=True)
        print("done:", re.findall(r"FE2-DONE bad=(\d+)", ser), flush=True)
    finally:
        b.stop()
    print("O66F DONE", flush=True)


if __name__ == "__main__":
    main()
