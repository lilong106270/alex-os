#!/usr/bin/env python3
"""o159: virgl 3D scouting - can the guest drive a virgl context?
Boots the demo rig with a virtio-gpu-gl-pci device under Xvfb +
llvmpipe (host has no /dev/dri render node, so egl-headless can
never start here; gtk,gl=on under Xvfb is the working path).
The guest probe (virtio_gpu_virgl_probe, runs at virtio_gpu_init)
negotiates VIRTIO_GPU_F_VIRGL and issues CTX_CREATE/CTX_DESTROY.
Verdict lines in serial:
  [VGPU] virgl feature negotiated
  [VIRGL] ctx_create resp=00001100
  [VIRGL] ctx_destroy resp=00001100
Plus the desktop must still come up (GHELLO SHOWN) proving the
2D path survives under the GL device. Verdict: RESULT: n/n PASS."""
import os, re, shutil, socket, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o159-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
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

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.08)

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.4)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial()[since:]:
            return True
        time.sleep(0.4)
    return False


KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
      "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
      "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
      "&": "shift-7", "%": "shift-5", "@": "shift-2",
      ":": "shift-semicolon", "=": "equal", ";": "semicolon",
      "\\": "backslash", ">": "shift-dot", "<": "shift-comma",
      ",": "comma", "#": "shift-3", "!": "shift-1",
      "{": "shift-bracket_left", "}": "shift-bracket_right",
      "[": "bracket_left", "]": "bracket_right", "~": "shift-grave",
      "`": "grave", "^": "shift-6"}


def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch


def main():
    # Xvfb: the GL display backend needs a real X server; llvmpipe
    # (LIBGL_ALWAYS_SOFTWARE=1) supplies software GL, no /dev/dri.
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
            "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        time.sleep(1)
        mon = Mon(SOCK1)

        def type_text(text, pace=0.30):
            for ch in text:
                mon.key(key_of(ch))
                time.sleep(pace)

        checks = []
        try:
            ok = wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
            print("boot READY:", ok, flush=True)
            checks.append(ok)
            s = serial()
            feat = "[VGPU] virgl feature negotiated" in s
            print("virgl feature negotiated:", feat, flush=True)
            checks.append(feat)
            cc = "[VIRGL] ctx_create resp=00001100" in s
            print("ctx_create resp 0x1100:", cc, flush=True)
            checks.append(cc)
            cd = "[VIRGL] ctx_destroy resp=00001100" in s
            print("ctx_destroy resp 0x1100:", cd, flush=True)
            checks.append(cd)
            healthy = ("[SFRAME] halting" not in s and "home-corrupt" not in s
                       and "park-offstack" not in s)
            print("no SFRAME halt / fault:", healthy, flush=True)
            checks.append(healthy)
            # 2D path must survive under the GL device: unlock, GHELLO.
            time.sleep(5)
            mon.click(640, 400)
            print("unlock:", wait_for("[WM] unlock", 30), flush=True)
            time.sleep(2.5)
            mon.click(400, 500)
            time.sleep(1.5)

            def launch(cmd, tag, budget):
                m = len(serial())
                type_text(cmd + "\n")
                if wait_for(f"{tag} STARTED", budget, m):
                    return m
                mon.key("ret")
                time.sleep(2)
                if wait_for(f"{tag} STARTED", 60, m):
                    return m
                m = len(serial())
                type_text(cmd + "\n")
                wait_for(f"{tag} STARTED", budget, m)
                return m

            m = launch("lxrun /wlrun /gtkhello", "GHELLO", 240)
            shown = wait_for("GHELLO SHOWN", 240, m)
            print("GHELLO shown:", shown, flush=True)
            checks.append(shown)
        finally:
            try:
                mon.cmd("quit", 0.3)
            except OSError:
                pass
            time.sleep(1)
            p.terminate()
    finally:
        xvfb.terminate()
    n = sum(1 for c in checks if c)
    print(f"RESULT: {n}/{len(checks)} PASS", flush=True)
    raise SystemExit(0 if n == len(checks) else 1)


if __name__ == "__main__":
    main()
