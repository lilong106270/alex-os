#!/usr/bin/env python3
"""o168 control: does a JS-initiated navigation (location.href) by
itself raise the tid1 stack high-water mark? Page has zero CSS and
zero o168 features. Compares [STK] hwm before/after the navigation."""
import os, re, shutil, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qemu_o168_test as T

BASE = os.path.expanduser("~/workspace/.scratch-o61/o168ctl-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
T.BASE = BASE
T.LOG = f"{BASE}/serial.log"
T.SOCK1 = f"{BASE}/mon1.sock"
T.SOCK2 = f"{BASE}/mon2.sock"
os.environ["LONGOS_QEMU_LOG_DIR"] = BASE

SITE = os.path.expanduser("~/workspace/.scratch-o61/o168-site")
REQLOG = os.path.join(SITE, "requests.log")
if os.path.exists(REQLOG):
    os.remove(REQLOG)
subprocess.run(["pkill", "-f", "o168-site/server.py"], capture_output=True)
time.sleep(1)
server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1)
ROOT = T.ROOT
subprocess.check_call(["python3", os.path.join(T.HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(T.HERE, "make_ext2_root.py"),
                       "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
    "-smp", "4", "-cpu", "max", "-m", "1024",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
    "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
    "-device", "nvme,serial=LONGOSO148,id=nv0",
    "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
    "-netdev", "user,id=n0",
    "-device", "ich9-usb-uhci1,id=uhci1",
    "-device", "usb-hub,bus=uhci1.0,port=1",
    "-device", "usb-kbd,bus=uhci1.0,port=1.1",
    "-device", "usb-mouse,bus=uhci1.0,port=1.2",
    "-display", "none", "-vga", "std", "-serial", f"file:{T.LOG}",
    "-monitor", f"unix:{T.SOCK1},server=on,wait=off",
    "-monitor", f"unix:{T.SOCK2},server=on,wait=off", "-no-reboot"],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1)
mon = T.Mon(T.SOCK1)
T.Mon(T.SOCK2)

def type_text(text, pace=0.30):
    for ch in text:
        mon.key(T.key_of(ch))
        time.sleep(pace)

try:
    ok = T.wait_for("[NVMe STORAGE] READY", 480)
    print("boot:", ok, flush=True)
    time.sleep(5)
    mon.click(640, 400)
    print("unlock:", T.wait_for("[WM] unlock", 30), flush=True)
    time.sleep(2.5)
    mon.click(400, 500)
    time.sleep(1.5)
    type_text("gui browser\n")
    print("browser open:", T.wait_for("[BROWSE] open", 30), flush=True)
    time.sleep(2)
    m = len(T.serial())
    T.seat_click(mon, 300, 85)
    time.sleep(0.5)
    type_text("http://10.0.2.2:18098/navonly.html\n")
    print("navonly loaded:", T.wait_for("[BROWSE] loaded bytes=", 90, m), flush=True)
    t0 = time.time()
    while time.time() - t0 < 60:
        try:
            if "c=nav" in open(REQLOG).read():
                break
        except OSError:
            pass
        time.sleep(1)
    time.sleep(4)
    s = T.serial()
    hwm = [int(v, 16) for v in re.findall(r"\[STK\] hwm tid1=([0-9A-Fa-f]+)", s)]
    print("STK tid1 hwm sequence:", [hex(v) for v in hwm], flush=True)
    print("CONTROL-RESULT max tid1 =", hex(max(hwm)) if hwm else "none", flush=True)
finally:
    p.terminate()
    try:
        p.wait(timeout=10)
    except Exception:
        p.kill()
    server.terminate()
