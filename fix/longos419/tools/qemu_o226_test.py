"""o226 acceptance: CJK vector-font antialiasing, pixel-level, in BOTH
renderer modes (the o177 font test only ever exercised the in-kernel
renderer -- its disk carries no /sbxrend, so the spawn fails over).

Page /aa.html: three left-aligned rows on the default dark theme:
  #L "AgWg"     Latin 24px (AA control)
  #C "中文测试" CJK   24px (the o177 #m content that measured 0)
  #G "中国人民" CJK   32px (the o177 ladder content)
Measurement is calibration-free: text bands are found by scanning the
screendump for bright-ink rows and grouping them, so a content-area
offset drift (the o177 #m artifact: fs.html click calibration placed
the window on binary UI text 31px above the real, fully-antialiased
content) cannot alias the verdict. A band passes when it contains
real mid-gray pixels (60<r<190, 60<g<200, 60<b<200 -- the o177
window); a 1-bit bitmap render contains exactly zero.

Modes via O226_MODE:
  loopback  test disk WITHOUT /sbxrend (in-kernel renderer thread)
  lx        test disk WITH /sbxrend (LONGOS_WITH_SBXREND=1): the
            production LX renderer process must do the drawing;
            serial must show no LX-SPAWN-FAIL and no
            "[FONT] cjk unavailable/parse failed" from either side.
EFI via O226_EFI (default build/BOOTX64.EFI). State dir via
O226_STATE (default ~/workspace/.scratch-o61/o226-state-<mode>).

Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, HTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = os.environ.get("O226_MODE", "loopback")
LX = MODE == "lx"
EFI = os.environ.get("O226_EFI") or os.path.join(ROOT, "build", "BOOTX64.EFI")
BASE = os.environ.get("O226_STATE") or os.path.expanduser(
    "~/workspace/.scratch-o61/o226-state-%s" % MODE)
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
PORT = 18096

AA = """<html><head><style>
#L{font-size:24px}#C{font-size:24px}#G{font-size:32px}
</style></head><body>
<div id="L">AgWg</div>
<div id="C">中文测试</div>
<div id="G">中国人民</div>
</body></html>"""


class SiteHandler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/aa.html"):
            body = AA.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()

    def log_message(self, *a):
        pass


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


HALT_SIGS = ("park-offstack", "bad-faddr", "[SFRAME] halting")


def halt_hit():
    s = serial()
    return any(sig in s for sig in HALT_SIGS)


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


def read_ppm(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6", parts[0]
    w, h = [int(v) for v in parts[1].split()]
    return w, h, parts[3]


def is_ink(c):
    return c[0] > 190 and c[1] > 200 and c[2] > 200


def is_mid(c):
    return 60 < c[0] < 190 and 60 < c[1] < 200 and 60 < c[2] < 200


def find_bands(w, h, buf):
    """Group bright-ink rows (content area only) into text bands.
    Returns [(y0, y1, x0, x1, ink, mid), ...] top to bottom."""
    def px(x, y):
        o = (y * w + x) * 3
        return buf[o], buf[o + 1], buf[o + 2]

    rows = []
    for y in range(120, min(h, 620)):
        n = 0
        for x in range(80, min(w, 1000)):
            if is_ink(px(x, y)):
                n += 1
        rows.append((y, n))
    bands = []
    cur = None
    gap = 0
    for y, n in rows:
        if n >= 6:
            if cur is None:
                cur = [y, y]
            cur[1] = y
            gap = 0
        elif cur is not None:
            gap += 1
            if gap > 3:
                bands.append(cur)
                cur = None
                gap = 0
    if cur is not None:
        bands.append(cur)
    out = []
    for y0, y1 in bands:
        if y1 - y0 + 1 < 14:  # UI chrome text / rules, not page rows
            continue
        ink = mid = 0
        x0, x1 = w, 0
        for y in range(y0, y1 + 1):
            for x in range(80, min(w, 1000)):
                c = px(x, y)
                if is_ink(c):
                    ink += 1
                    if x < x0: x0 = x
                    if x > x1: x1 = x
                elif is_mid(c):
                    mid += 1
        out.append((y0, y1, x0, x1, ink, mid))
    return out


def ascii_band(w, buf, band, xmax=110):
    y0, y1, x0, x1, ink, mid = band
    chars = " .:-=+*#%@"
    lines = []
    for y in range(y0, y1 + 1):
        line = ""
        for x in range(x0, x0 + xmax):
            o = (y * w + x) * 3
            lum = (int(buf[o]) + int(buf[o + 1]) + int(buf[o + 2])) // 3
            line += chars[min(9, lum * 10 // 256)]
        lines.append(line)
    return "\n".join(lines)


def main():
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print(("PASS " if ok else "FAIL ") + name + (" " + detail if detail else ""), flush=True)

    server = HTTPServer(("0.0.0.0", PORT), SiteHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    try:
        subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                               "--efi", EFI,
                               "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
        maker_out = f"{BASE}/maker.log"
        env = dict(os.environ)
        if LX:
            env["LONGOS_WITH_SBXREND"] = "1"
        else:
            env.pop("LONGOS_WITH_SBXREND", None)
        with open(maker_out, "w") as mf:
            subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                                   "--out", f"{BASE}/ext2-data.raw"],
                                  stdout=mf, stderr=subprocess.STDOUT, env=env)
    except Exception:
        server.shutdown()
        raise
    maker_log = open(maker_out).read()
    check("maker copied the CJK vector face onto the test disk",
          "CJK vector face: 1950544 bytes -> /FONT/NotoSansCJKsc-subset.ttf" in maker_log)
    if LX:
        check("maker copied /sbxrend (LX gate disk)", "sbxrend: copied" in maker_log)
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
    mon2 = Mon(SOCK2)

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    try:
        ok = wait_for("[NVMe STORAGE] READY", 480)
        check("boot to desktop (NVMe READY)", ok)
        if not ok:
            print(serial()[-3000:], flush=True)
            print("RESULT: %d/%d PASS" % (sum(checks), len(checks)), flush=True)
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

        url = f"http://10.0.2.2:{PORT}/aa.html"
        nav_ok = False
        for _ in range(2):
            mark = len(serial())
            seat_click(mon, 300, 85)
            time.sleep(0.5)
            type_text(url + "\n")
            okk = wait_for("[BROWSE] loaded bytes=", 90, mark)
            time.sleep(4)
            seg = serial()[mark:]
            lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
            if okk and lb and int(lb[-1], 16) > 0:
                nav_ok = True
                break
        check("aa.html loads", nav_ok)
        time.sleep(3)
        mon2.cmd("screendump " + f"{BASE}/aa1.ppm", 2.0)
        time.sleep(2.5)
        mon2.cmd("screendump " + f"{BASE}/aa2.ppm", 2.0)
        time.sleep(1)

        s = serial()
        check("[FONT] cjk loaded present", "[FONT] cjk loaded" in s)
        check("no [FONT] cjk unavailable / parse failed",
              "[FONT] cjk unavailable" not in s and "[FONT] cjk parse failed" not in s)
        if LX:
            check("LX renderer spawned (no LX-SPAWN-FAIL)", "LX-SPAWN-FAIL" not in s)
            check("LX renderer presented frames", "[SBX] PRESENT" in s)

        for tag, ppm in (("early", "aa1.ppm"), ("late", "aa2.ppm")):
            w, h, buf = read_ppm(f"{BASE}/{ppm}")
            bands = find_bands(w, h, buf)
            print(f"[{tag}] bands: " + "; ".join(
                "y=%d..%d h=%d x=%d..%d ink=%d mid=%d" % (b[0], b[1], b[1] - b[0] + 1, b[2], b[3], b[4], b[5])
                for b in bands), flush=True)
            if tag == "late":
                check("exactly 3 text bands (L/C/G)", len(bands) == 3, "n=%d" % len(bands))
                if len(bands) == 3:
                    bl, bc, bg = bands
                    check("Latin 24px band height ~24", 16 <= bl[1] - bl[0] + 1 <= 30,
                          "h=%d" % (bl[1] - bl[0] + 1))
                    check("CJK 24px band height ~24", 16 <= bc[1] - bc[0] + 1 <= 30,
                          "h=%d" % (bc[1] - bc[0] + 1))
                    check("CJK 32px band height ~32", 24 <= bg[1] - bg[0] + 1 <= 40,
                          "h=%d" % (bg[1] - bg[0] + 1))
                    check("Latin 24px has AA mid-gray", bl[5] >= 40, "midgray=%d" % bl[5])
                    check("CJK 24px has AA mid-gray (中文测试)", bc[5] >= 60, "midgray=%d" % bc[5])
                    check("CJK 32px has AA mid-gray (中国人民)", bg[5] >= 100, "midgray=%d" % bg[5])
                    print("--- CJK 24px band (中文测试) ---\n" + ascii_band(w, buf, bc), flush=True)
                    print("--- CJK 32px band (中国人民) ---\n" + ascii_band(w, buf, bg), flush=True)
        check("no halt signature", not halt_hit())
    finally:
        try:
            p.terminate()
        except Exception:
            pass
        server.shutdown()
    print("RESULT: %d/%d PASS" % (sum(checks), len(checks)), flush=True)


if __name__ == "__main__":
    main()
