#!/usr/bin/env python3
"""o173 20-site static spot check (local mirror口径, cf. o161).

The 20 sites from the o161 table are mirrored host-side into
~/workspace/.scratch-o61/o173-sites/tNN/ (static HTML + up to 3 main
stylesheets, hrefs rewritten local; pages capped ~1.15MB) and served
on :18093. The guest opens each mirror over plain HTTP on the LAN:
this measures FETCH + PARSE + LAYOUT of real-world markup only.
Host egress goes through a MITM proxy, so no claim is made about
real per-site TLS handshakes (o163/o164/o166 already proved the
TLS 1.2 ECDHE / TLS 1.3 / CA-chain capability separately).

Per site we record: loaded bytes, layout ms, box count, degradation
counters ([CSS] flex/grid degraded + flex-part/grid-part, [TXT],
[SEL] dyn-part) and any halt sentinel. Grading:
  A = opens, boxes >= 20, no halt, part counters small
  B = opens but heavy degradation counters / tiny box count
  C = does not open (bytes=0) -- reason from the mirror meta
Output: one SITE line per site + a final SITES-DONE line; the run
itself only hard-fails on a guest halt sentinel.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o173-sites-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o173-sites")

SITES = [("t01", "baidu.com"), ("t02", "taobao.com"), ("t03", "jd.com"),
         ("t04", "bilibili.com"), ("t05", "zhihu.com"), ("t06", "weibo.com"),
         ("t07", "qq.com"), ("t08", "alipay.com"), ("t09", "12306.cn"),
         ("t10", "douyin.com"), ("t11", "google.com"), ("t12", "mail.google.com"),
         ("t13", "github.com"), ("t14", "youtube.com"), ("t15", "wikipedia.org"),
         ("t16", "stackoverflow.com"), ("t17", "goofish.com"), ("t18", "aliyun.com"),
         ("t19", "sanmina.com"), ("t20", "oracle.com")]


class Mon:
    def __init__(self, path):
        self.path = path
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
        self.drain()

    def reconnect(self):
        # o203: mon1 died silently mid-run twice (rounds 3, 5); cmd() used to
        # swallow OSError and drop all later input. Reconnect once and retry.
        try:
            self.s.close()
        except OSError:
            pass
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.settimeout(5)
        self.s.connect(self.path)
        print("[MON] reconnected", flush=True)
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
            try:
                self.reconnect()
                self.s.sendall((c + "\n").encode())
            except OSError:
                print("[MON] reconnect failed, dropping:", c, flush=True)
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
    server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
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

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    results = []
    try:
        ok = wait_for("[NVMe STORAGE] READY", 480)
        print("boot:", ok, flush=True)
        if not ok:
            print(serial()[-3000:], flush=True)
            return
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        print("browser open:", wait_for("[BROWSE] open", 30), flush=True)
        time.sleep(2)

        def nav(url, budget=150):
            for _ in range(2):
                mark = len(serial())
                seat_click(mon, 300, 85)
                time.sleep(0.5)
                type_text(url + "\n")
                got = wait_for("[BROWSE] loaded bytes=", budget, mark)
                time.sleep(4)
                seg = serial()[mark:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
                if got and lb:
                    return seg, int(lb[-1], 16)
            return serial()[mark:], 0

        def field(seg, tag, name):
            got = None
            for line in seg.splitlines():
                if line.startswith(tag):
                    m = re.search(name + r"=([0-9A-Fa-f]+)", line)
                    if m:
                        got = int(m.group(1), 16)
            return got

        for slug, name in SITES:
            seg, nbytes = nav(f"http://10.0.2.2:18093/{slug}/")
            lay = None
            for line in seg.splitlines():
                if line.startswith("[LAYOUT]"):
                    m = re.search(r"ms=([0-9A-Fa-f]+) boxes=([0-9A-Fa-f]+)", line)
                    if m:
                        lay = (int(m.group(1), 16), int(m.group(2), 16))
            fdeg = field(seg, "[CSS]", "display:flex degraded")
            gdeg = field(seg, "[CSS]", "display:grid degraded")
            fpart = field(seg, "[CSS]", "flex-part") or 0
            gpart = field(seg, "[CSS]", "grid-part") or 0
            gridn = field(seg, "[CSS]", "grid") or 0
            halt = any(w in seg for w in ("park-offstack", "halting", "SFRAME"))
            parts = fpart + gpart
            if nbytes == 0:
                grade = "C"
            elif halt:
                grade = "HALT"
            elif lay and lay[1] >= 20 and parts <= 20 and (fdeg or 0) == 0 and (gdeg or 0) == 0:
                grade = "A"
            else:
                grade = "B"
            row = (slug, name, nbytes, lay, fdeg, gdeg, gridn, parts, grade)
            results.append(row)
            print("SITE %s %s bytes=%d layout=%s fdeg=%s gdeg=%s grid=%d parts=%d grade=%s"
                  % (slug, name, nbytes, lay, fdeg, gdeg, gridn, parts, grade), flush=True)
        s = serial()
        halt_all = [w for w in ("park-offstack", "halting") if w in s]
        print("SITES-DONE halt-sentinels:", halt_all, flush=True)
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()
        server.terminate()


if __name__ == "__main__":
    main()
