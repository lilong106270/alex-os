#!/usr/bin/env python3
"""o153: form submission (GET + POST) for the native browser.
Boots the demo rig WITH virtio-gpu, opens the native browser, and drives
it through the o150 test site (10.0.0.2:18099 - slirp gateway).
T1: GET form -> click [Go] -> server must see GET /echo?q=hello.
T2: POST form -> click [Send] -> server must see POST /echo body=q=world.
Scores from the host server requests.log + guest serial.
Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o153-state")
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


def seat_move(mon, x, y, settle=2.5):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(settle)


def seat_click(mon, x, y):
    seat_move(mon, x, y, 2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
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
        "-device", "virtio-gpu-pci",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    server = subprocess.Popen(["python3", os.path.expanduser("~/workspace/.scratch-o61/o150-site/server.py")],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    checks = []

    def reqlog():
        try:
            return open(os.path.expanduser("~/workspace/.scratch-o61/o150-site/requests.log")).read()
        except OSError:
            return ""

    def nav(url, budget=40):
        m = len(serial())
        seat_click(mon, 300, 85)          # address bar
        time.sleep(0.5)
        type_text(url + "\n")
        ok = wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        return ok

    try:
        ok = wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        print("browser open:", wait_for("[BROWSE] open", 30), flush=True)
        time.sleep(2)
        B = "http://10.0.2.2:18099"
        # T1: form GET
        m = len(serial())
        print("T1 nav form-get:", nav(f"{B}/form-get.html"), flush=True)
        seat_click(mon, 200, 184)  # o199: +24px, tab bar moved content down (ctop 34->58)          # [Go] submit button (FORM diag: line 2)
        time.sleep(3)
        rl = reqlog()
        s = serial()[m:]
        get_hit = "GET /echo?q=hello" in rl
        submit_line = "[BROWSE] submit form=" in s and "GET" in s
        echo_page = "/echo?q=hello" in s
        print("T1 GET submit: server saw GET /echo?q=hello:", get_hit,
              "| submit line:", submit_line, "| echo page:", echo_page, flush=True)
        checks.append(get_hit and echo_page)
        # T2: form POST
        m = len(serial())
        print("T2 nav form-post:", nav(f"{B}/form-post.html"), flush=True)
        seat_click(mon, 200, 184)  # o199: +24px, tab bar moved content down (ctop 34->58)          # [Send] submit button (FORM diag: line 2)
        time.sleep(3)
        rl = reqlog()
        s = serial()[m:]
        post_hit = "POST /echo" in rl and "body=q=world" in rl
        submit_line = "[BROWSE] submit form=" in s and "POST" in s
        echo_page = "/echo" in s
        print("T2 POST submit: server saw POST /echo body=q=world:", post_hit,
              "| submit line:", submit_line, "| echo page:", echo_page, flush=True)
        checks.append(post_hit and echo_page)
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()
        try:
            p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            p.kill()
        except Exception:
            pass


if __name__ == "__main__":
    main()
