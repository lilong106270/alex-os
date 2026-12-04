#!/usr/bin/env python3
"""o172 acceptance: selector completion (combinators, compounds,
attribute selectors, structural pseudo-classes), CSS var(), @media
and @import; plus an o171 regression subset (rel/z/clip geometry).

Rig mirrors qemu_o170_test.py (GOP-only: screendump shows the real
framebuffer; pixel checks are limited to border-color presence in
expected screen regions, never full-frame assertions).

Pages served by ~/workspace/.scratch-o61/o171-site/server.py (:18095):
  /rel.html   relative offset: flow position kept, visual shifted
  /abs.html   absolute four corners vs a relative ancestor (incl.
              right/bottom back-computation), % width, root-anchored
              element with no positioned ancestor
  /fixed.html fixed bar: stays at the viewport top after PageDown
  /z.html     z-index overlap: draw order + overlap click goes to
              the top element (beacon + [CLICK] z=)
  /clip.html  overflow:hidden vertical clip (lines below the box
              bottom must not paint) + horizontal clip
Expected geometry is hand-derived; the root content width RW is read
from the [BOX] dump. The [BOX] dump prints VISUAL x/y (o171).
Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o172-state-" + (sys.argv[1] if len(sys.argv) > 1 else "run1"))
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SHOT_REL = f"{BASE}/rel.ppm"
SHOT_FIXED1 = f"{BASE}/fixed1.ppm"
SHOT_FIXED2 = f"{BASE}/fixed2.ppm"
SHOT_Z = f"{BASE}/z.ppm"
SHOT_CLIP = f"{BASE}/clip.ppm"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o172-site")
SITE171 = os.path.expanduser("~/workspace/.scratch-o61/o171-site")
REQLOG = os.path.join(SITE, "requests.log")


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


def last_boxes(text):
    boxes = {}
    cur = None
    for line in text.splitlines():
        if line.startswith("[LAYOUT]"):
            cur = {}
            boxes = cur
        elif line.startswith("[BOX]") and cur is not None:
            m = re.search(r"id=(\S+).*?x=([0-9A-Fa-f]+) y=([0-9A-Fa-f]+) w=([0-9A-Fa-f]+) h=([0-9A-Fa-f]+) cx=([0-9A-Fa-f]+) cy=([0-9A-Fa-f]+) cw=([0-9A-Fa-f]+) ch=([0-9A-Fa-f]+) d=([0-9A-Fa-f]+)(?: pos=([0-9A-Fa-f]+) z=([0-9A-Fa-f]+))?", line)
            if m:
                vals = [int(v, 16) for v in m.groups()[1:10]]
                d = dict(zip(["x", "y", "w", "h", "cx", "cy", "cw", "ch", "d"], vals))
                if m.group(11):
                    d["pos"] = int(m.group(11), 16)
                    z = int(m.group(12), 16)
                    d["z"] = z - (1 << 32) if z > 0x7FFFFFFF else z
                boxes[m.group(1)] = d
    return boxes


def last_css_position(text):
    got = None
    for line in text.splitlines():
        if line.startswith("[CSS] position:"):
            got = line
    return got


def css_field(line, name):
    m = re.search(name + r"=([0-9A-Fa-f]+)", line or "")
    return int(m.group(1), 16) if m else None


def last_click(text):
    got = None
    for line in text.splitlines():
        if line.startswith("[CLICK]"):
            got = line
    return got


def last_els(text):
    seg = text.split("[LAYOUT]")[-1]
    els = {}
    bytag = {}
    for line in seg.splitlines():
        if line.startswith("[EL]"):
            m = re.search(r"tag=(\S+) id=(\S+) fg=([0-9A-Fa-f]+) bg=([0-9A-Fa-f]+) bold=([0-9A-Fa-f]+) cix=([0-9A-Fa-f]+)", line)
            if m:
                d = {"tag": m.group(1), "id": m.group(2),
                     "fg": int(m.group(3), 16), "bg": int(m.group(4), 16),
                     "bold": int(m.group(5), 16), "cix": int(m.group(6), 16)}
                bytag.setdefault(d["tag"], []).append(d)
                if d["id"] != "-":
                    els[d["id"]] = d
    return els, bytag


def last_sel(text):
    seg = text.split("[LAYOUT]")[-1]
    got = None
    for line in seg.splitlines():
        if line.startswith("[SEL]"):
            got = line
    return got


def sel_field(line, name):
    m = re.search(name + r"=([0-9A-Fa-f]+)", line or "")
    return int(m.group(1), 16) if m else None


def read_ppm(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6", parts[0]
    w, h = [int(v) for v in parts[1].split()]
    return w, h, parts[3]


def px(buf, w, x, y):
    o = (y * w + x) * 3
    return buf[o], buf[o + 1], buf[o + 2]


def count_color(buf, w, h, x0, y0, x1, y1, pred):
    n = 0
    for yy in range(max(0, y0), min(h, y1)):
        for xx in range(max(0, x0), min(w, x1)):
            if pred(px(buf, w, xx, yy)):
                n += 1
    return n


def is_green(c):
    return c[1] > 120 and c[0] < 110 and c[2] < 110


def is_red(c):
    return c[0] > 150 and c[1] < 110 and c[2] < 110


def main():
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print(("PASS " if ok else "FAIL ") + name + (" " + detail if detail else ""), flush=True)

    def reqlog():
        try:
            return open(REQLOG).read()
        except OSError:
            return ""

    def wait_req_since(mark, pat, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if pat in reqlog()[mark:]:
                return True
            time.sleep(1)
        return False

    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    if os.path.exists(REQLOG):
        os.remove(REQLOG)
    subprocess.run(["pkill", "-f", "o172-site/server.py"], capture_output=True)
    time.sleep(1)
    server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    server171 = subprocess.Popen([sys.executable, os.path.join(SITE171, "server.py")],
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
        "-device", "nvme,serial=LONGOSO172,id=nv0",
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

    def nav(url, budget=90):
        for _ in range(2):
            m = len(serial())
            seat_click(mon, 300, 85)
            time.sleep(0.5)
            type_text(url + "\n")
            ok = wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            seg = serial()[m:]
            lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
            if ok and lb and int(lb[-1], 16) > 0:
                return True
        return ok

    try:
        ok = wait_for("[NVMe STORAGE] READY", 480)
        check("boot to desktop (NVMe READY)", ok)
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
        B = "http://10.0.2.2:18095"

        def rootw(text):
            m = re.search(r"\[BOX\] i=00000000 .*?cw=([0-9A-Fa-f]+)", text.split("[LAYOUT]")[-1])
            return int(m.group(1), 16) if m else 800

        def expect(bx, elid, **exp):
            b = bx.get(elid)
            if b is None:
                check("#%s present" % elid, False, "ids=" + ",".join(sorted(bx.keys())))
                return
            bad = {k: (b.get(k), v) for k, v in exp.items() if b.get(k) != v}
            check("#%s geometry %s" % (elid, exp), not bad, str(bad))

        B2 = "http://10.0.2.2:18096"
        UNSET = 0xFFFFFFFF

        def expect_el(els, elid, **exp):
            e = els.get(elid)
            if e is None:
                check("#%s in [EL] dump" % elid, False, "ids=" + ",".join(sorted(els.keys())))
                return
            bad = {k: (hex(e.get(k, -1)), hex(v)) for k, v in exp.items() if e.get(k) != v}
            check("#%s style %s" % (elid, exp), not bad, str(bad))

        def expect_sel(s, **exp):
            line = last_sel(s)
            bad = {k: (sel_field(line, k), v) for k, v in exp.items()
                   if sel_field(line, k) is None or sel_field(line, k) < v}
            check("[SEL] counters %s" % exp, not bad, str(line))

        def rootw(text):
            m = re.search(r"\[BOX\] i=00000000 .*?cw=([0-9A-Fa-f]+)", text.split("[LAYOUT]")[-1])
            return int(m.group(1), 16) if m else 800

        # ---- A: combinators ----
        ok = nav(f"{B2}/comb.html")
        check("comb.html loads", ok)
        time.sleep(2)
        s = serial()
        els, bytag = last_els(s)
        expect_el(els, "x1", fg=0x112233)   # descendant through grandparent
        expect_el(els, "x2", fg=0x112233)   # descendant direct
        expect_el(els, "d1", fg=0x445566)   # child combinator hit
        expect_el(els, "a", fg=0x778899)    # adjacent sibling hit (later #q+#a miss must not override)
        expect_el(els, "b", fg=0x99AABB)    # general sibling hit
        expect_el(els, "deep", fg=UNSET)    # no rule touches it
        expect_el(els, "mid", fg=UNSET)
        expect_sel(s, desc=2, child=2, adj=2, sib=1)

        # ---- B: compounds + specificity ----
        ok = nav(f"{B2}/comp.html")
        check("comp.html loads", ok)
        time.sleep(2)
        s = serial()
        els, bytag = last_els(s)
        expect_el(els, "ab", fg=0x102030)   # .a.b (20) beats .a (10) despite source order
        expect_el(els, "ao", fg=0x405060)
        expect_el(els, "tid", fg=0x708090)  # tag#id compound
        expect_el(els, "pc", fg=0x0A0B0C)   # tag.cls compound
        expect_el(els, "spec", fg=0x111111) # id(100) > class(10) > tag(1), order-independent
        expect_el(els, "spec2", bg=0x778899) # div#id (101) beats #id (100)

        # ---- C: attribute selectors ----
        ok = nav(f"{B2}/attr.html")
        check("attr.html loads", ok)
        time.sleep(2)
        s = serial()
        els, bytag = last_els(s)
        expect_el(els, "e1", fg=0x202020, bg=UNSET)  # [attr=v] beats [attr]; ~= misses
        expect_el(els, "e2", fg=0x101010, bg=0x303030)  # presence + [attr~=tok]
        expect_el(els, "e3", fg=0x404040)   # [attr|=pre]
        expect_el(els, "e4", fg=0x505050)   # [attr^=st]
        expect_el(els, "e5", fg=0x606060)   # [attr$=nd]
        expect_el(els, "e6", fg=0x707070)   # [attr*=mid]
        expect_el(els, "e7", fg=UNSET, bg=UNSET)  # no attribute: nothing matches
        expect_sel(s, attr=8)

        # ---- D: structural pseudo-classes ----
        ok = nav(f"{B2}/pseudo.html")
        check("pseudo.html loads", ok)
        time.sleep(2)
        s = serial()
        els, bytag = last_els(s)
        expect_el(els, "l1", fg=0x111111)  # :first-child (bold inherits the ul UA default 1, not asserted)
        expect_el(els, "l2", bold=1)               # nth-child(2n)
        expect_el(els, "l3", bg=0x333333)  # nth-child(3)
        expect_el(els, "l4", fg=0x222222, bold=1)  # :last-child (close fixup) + nth(2n)
        expect_el(els, "p1", fg=0x444444)          # :first-of-type (2nd child, 1st p)
        expect_el(els, "p2", fg=0x555555, bg=0x666666)  # :last-of-type (types fixup) + nth-of-type(2)
        expect_el(els, "mt", bg=0x777777)          # :empty hit (bg does not inherit)
        expect_el(els, "nm", bg=UNSET)             # :empty miss (has text)
        expect_el(els, "n1", fg=0x787878)          # :not(.y) hit
        expect_el(els, "n2", fg=0x010203)          # :not(.y) miss: keeps inherited :root color
        hv = els.get("hv")
        check("a:hover counted but NOT applied", hv is not None and hv["fg"] != 0xABCDEF, str(hv))
        htmls = bytag.get("html", [])
        check(":root matches html", bool(htmls) and htmls[0]["fg"] == 0x010203, str(htmls[:1]))
        expect_sel(s, pseudo=10, **{"dyn-part": 1})

        # ---- E: var() ----
        ok = nav(f"{B2}/var.html")
        check("var.html loads", ok)
        time.sleep(2)
        s = serial()
        els, bytag = last_els(s)
        bx = last_boxes(s)
        expect_el(els, "vchild", fg=0x112233)  # inherited custom property
        expect_el(els, "vover", fg=0x445566)   # element's own definition wins
        expect_el(els, "vnest", fg=0x112233)   # nested var() in fallback
        expect_el(els, "vfb", fg=0x667788)     # literal fallback
        expect_el(els, "vbad", fg=UNSET)       # undefined, no fallback: declaration invalid
        expect_el(els, "vcyc", fg=UNSET)       # cyclic references: invalid, no hang
        expect(bx, "vchild", x=7)              # margin-left:var(--pad) = 7px
        expect_sel(s, var=4, varfb=1, varbad=1, varcyc=1)

        # ---- F: @media + @import ----
        ok = nav(f"{B2}/media.html")
        check("media.html loads", ok)
        time.sleep(2)
        s = serial()
        els, bytag = last_els(s)
        RW = rootw(s)
        print("media basis root width:", RW, flush=True)
        expect_el(els, "m1", fg=0x222222, bg=UNSET)  # min-width hit; max-width miss; print + unknown-feature blocks skipped
        expect_el(els, "m2", fg=0x666666, bg=0x777777)  # local rule + imported bg
        expect_el(els, "m3", fg=0x135713)          # imported sheet only
        expect_sel(s, medon=1, medoff=1, medtype=1, medunk=1, imp=1)

        # ---- G: o171 regression subset (pos/z/clip geometry) ----
        ok = nav(f"{B}/rel.html")
        check("o171 rel.html loads", ok)
        time.sleep(2)
        s = serial()
        bx = last_boxes(s)
        expect(bx, "sib1", x=0, y=0, h=32)
        expect(bx, "rel", x=24, y=44, w=204, h=44, pos=1)
        expect(bx, "sib2", x=0, y=76)
        check("o171 rel counted", css_field(last_css_position(s), "relative") == 1,
              str(last_css_position(s)))
        ok = nav(f"{B}/z.html")
        check("o171 z.html loads", ok)
        time.sleep(2)
        s = serial()
        bx = last_boxes(s)
        expect(bx, "card", x=0, y=0, w=300, h=120, pos=1)
        expect(bx, "under", x=0, y=0, w=124, h=64, pos=2, z=1)
        expect(bx, "over", x=40, y=20, w=124, h=64, pos=2, z=5)
        ok = nav(f"{B}/clip.html")
        check("o171 clip.html loads", ok)
        time.sleep(2)
        s = serial()
        bx = last_boxes(s)
        expect(bx, "clip", x=0, y=0, w=204, h=52)
        clipn = css_field(last_css_position(s), "clip")
        check("o171 overflow clip counted (>=2)", clipn is not None and clipn >= 2,
              str(last_css_position(s)))

        # ---- global health ----
        s = serial()
        bad = [w for w in ("[FAULT]", "SFRAME", "park-offstack", "halting") if w in s]
        check("zero FAULT/SFRAME/park-offstack/halting", not bad, str(bad))
        check("[SWIN] window line present (o165)", "[SWIN] window" in s)
        hwm = [int(v, 16) for v in re.findall(r"\[STK\] hwm tid1=([0-9A-Fa-f]+)", s)]
        print("STK hwm tid1 values:", [hex(v) for v in hwm], "max:", hex(max(hwm)) if hwm else "none", flush=True)
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()
        server.terminate()
        server171.terminate()
    npass = sum(checks)
    print("RESULT: %d/%d PASS" % (npass, len(checks)), flush=True)


if __name__ == "__main__":
    main()
