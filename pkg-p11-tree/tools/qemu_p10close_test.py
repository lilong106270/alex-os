#!/usr/bin/env python3
"""P10 closing checks: install-media flow + /CA.BND seeding (o166 gap).

Phase 0 (installer flow, make_diag_media pattern): boot the standard
disk + data disk + blank 448 MiB disk, run `install <id> confirm`.
The installer must seed /CA.BND from the bundle embedded in its own
image (tools/cabnd.py, release-signed):
  - serial shows "[INSTALL] cabnd sig ok len=0002014F" and
    "[INSTALL] seeded /CA.BND sha512=<digest of the host-side bundle>"
  - Phase 0 install itself PASSes.
The produced media is copied to the --img path (the shipped
AlexOS-6.9-P10-install.img).

Phase B: boot the media STANDALONE (the installed system):
  - boots to a writable system volume ("[NVMe STORAGE] READY")
  - the browser nav to the local o166 TLS server (chain anchored in
    the o166 test root, which ships inside /CA.BND's test_roots)
    succeeds: "[TLS] castore bytes=0002014F" proves the RUNTIME read
    exactly the seeded store, and "[TLS] handshake ok ver=1.3"
    proves the chain anchored - the same bytes install.c verified
    at install time (sha512 printed there, store length here).
"""
import argparse, hashlib, os, shutil, subprocess, sys, time
BASE = os.path.expanduser("~/workspace/.scratch-o61/p10close-state")
os.environ["O55_NONET"] = "1"
# NOTE: LONGOS_QEMU_LOG_DIR must be left UNSET here: qemu_o55_test
# mkdtemps its own TMP under it (or /tmp). The monitor socket path
# problem does not exist with the module's own short /tmp TMP -
# earlier failures were this harness pointing TMP at a long path,
# plus a duplicate-netdev collision now fixed via O55_NONET.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qemu_o55_test as O
import cabnd

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TLS166 = os.path.expanduser("~/workspace/.scratch-o61/o166-tls")
SITE166 = os.path.expanduser("~/workspace/.scratch-o61/o166-site")
RESULTS = os.path.expanduser("~/workspace/longos-419/results")

checks = []
def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)

def start_server(ver, chain, key, ciphers, tag):
    slog = os.path.join(BASE, f"server-{tag}.log")
    if os.path.exists(slog):
        os.unlink(slog)
    env = dict(os.environ)
    env["O166_CHAIN"] = os.path.join(TLS166, chain)
    env["O166_KEY"] = os.path.join(TLS166, key)
    env["O166_VER"] = ver
    env["O166_CIPHERS"] = ciphers
    env["O166_SITE"] = SITE166
    env["O166_LOG"] = slog
    p = subprocess.Popen(["python3", os.path.join(TLS166, "o166_server.py")],
                         env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    t0 = time.time()
    while time.time() - t0 < 20:
        try:
            if "LISTEN" in open(slog).read():
                time.sleep(0.5)
                return p
        except OSError:
            pass
        time.sleep(0.3)
    raise RuntimeError(f"o166 server {tag} did not start")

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

def seat_move(b, x, y, settle=2.5):
    px, py = b.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        b.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    b.pos = [x, y]
    time.sleep(settle)

def seat_click(b, x, y):
    seat_move(b, x, y, 2.5)
    b.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    b.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)

def type_text(b, text, pace=0.30):
    for ch in text:
        b.key(key_of(ch))
        time.sleep(pace)

def wait_either(b, needles, timeout, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        seg = b.serial()[since:]
        for i, nd in enumerate(needles):
            if nd in seg:
                return i
        time.sleep(0.4)
    return -1

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    a = ap.parse_args()
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    if os.path.isdir(BASE):
        shutil.rmtree(BASE)
    os.makedirs(BASE)
    O.LOG = f"{BASE}/serial.log"

    bundle, n_pub, n_test, _ = cabnd.build_bundle()
    bsha = hashlib.sha512(bundle).hexdigest()
    print(f"host bundle: {len(bundle)} bytes sha512={bsha}", flush=True)

    # ---------------- Phase 0: produce the install media ----------
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", f"{BASE}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    with open(f"{BASE}/media.raw", "wb") as f:
        f.truncate(448 * 1024 * 1024)
    # The monitor socket path under BASE exceeds QEMU's unix-socket
    # length limit (~107 B) and QEMU exits instantly. Shorten only
    # the class's TMP (VARS file + monitor socket land in /tmp, both
    # small); our disk drives and the serial LOG use absolute paths.
    SH = "/tmp/p10c"
    shutil.rmtree(SH, ignore_errors=True)
    os.makedirs(SH)   # O.TMP already points here via the env override
    b = O.Boot("P0", [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/nvme-data.raw",
        "-drive", f"if=none,id=d2,format=raw,file={BASE}/media.raw",
        "-device", "nvme,serial=LONGOSP10,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "nvme-ns,drive=d2,bus=nv0,nsid=2",
        "-device", "virtio-gpu-pci",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n1",
        "-netdev", "user,id=n1",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
    ])
    try:
        # The ESP this producer writes now carries the bundle-embedded
        # image (~264 MiB in the two slot files); the loader stage in
        # this rig has been observed to take much longer than the old
        # 480 s budget under host contention, so allow more.
        check("P0 boot READY", b.wait_for("[NVMe STORAGE] READY", 1500))
        seg = b.serial()
        check("P0 selfimg captured", "[SELFIMG] captured" in seg)
        check("P0 cabnd mirror captured", "[CABND] captured size=000000000002014F" in seg)
        m = len(b.serial())
        b.type_text("install\n")
        check("P0 disk list", b.wait_for("[INSTALL] disk id=", 40, m))
        disks = O.parse_disks(b.serial()[m:])
        tgt = [d for d in disks if not d[2] and d[1] == O.MEDIA_SECS]
        check("P0 media disk found", len(tgt) == 1)
        mid = tgt[0][0]
        m = len(b.serial())
        b.type_text(f"install {mid} confirm\n")
        check("P0 install PASS", b.wait_for(f"[INSTALL] PASS id={mid:08X}", 300, m))
        seg = b.serial()[m:]
        check("P0 cabnd sig ok", "[INSTALL] cabnd sig ok len=0002014F" in seg)
        check("P0 cabnd seeded sha512 == host bundle",
              f"[INSTALL] seeded /CA.BND sha512={bsha}" in seg)
        check("P0 no fault lines",
              "[FAULT]" not in seg and "halting" not in seg)
    finally:
        b.stop()
    if a.img != f"{BASE}/media.raw":
        shutil.copyfile(f"{BASE}/media.raw", a.img)
    else:
        a.img = f"{BASE}/media.raw"
    print("install image:", a.img, os.path.getsize(a.img), flush=True)
    if os.environ.get("P10C_PHASE0_ONLY"):
        tot = len(checks)
        print(f"RESULT: {sum(checks)}/{tot} PASS (phase 0 only)", flush=True)
        return

    # ---------------- Phase B: boot the installed system ----------
    O.LOG = f"{BASE}/serial-PB.log"
    srv = start_server("13", "chain_full.pem", "leaf1.key.pem", "", "p10close")
    b = O.Boot("PB", [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/media.raw",
        "-device", "virtio-gpu-pci",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n1",
        "-netdev", "user,id=n1",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
    ])
    try:
        check("B boot READY (installed volume)",
              b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 1500))
        check("B cabnd mirror on installed boot", "[CABND] captured" in b.serial())
        time.sleep(5)
        b.cmd("mouse_move 0 0", 0.2)
        # unlock + focus terminal (Mon.click equivalent via Boot)
        def click(x, y):
            px, py = b.pos
            b.cmd(f"mouse_move {x - px} {y - py}", 0.4)
            b.pos = [x, y]
            time.sleep(1.4)
            b.cmd("mouse_button 1", 0.25)
            time.sleep(0.35)
            b.cmd("mouse_button 0", 0.25)
            time.sleep(0.5)
        click(640, 400)
        check("B unlock", b.wait_for("[WM] unlock", 30))
        time.sleep(2.5)
        click(400, 500)
        time.sleep(1.5)
        type_text(b, "gui browser\n")
        check("B browser open", b.wait_for("[BROWSE] open", 30))
        time.sleep(2)
        m = len(b.serial())
        seat_click(b, 300, 85)          # address bar
        time.sleep(0.5)
        type_text(b, "https://10.0.2.2:18443/\n")
        hit = wait_either(b, ["[BROWSE] loaded bytes=", "[NET] https fail"], 150, m)
        check("B https page loaded", hit == 0)
        seg = b.serial()[m:]
        check("B castore bytes == seeded bundle", "[TLS] castore bytes=0002014F" in seg)
        check("B handshake ok TLS 1.3 anchored", "[TLS] handshake ok ver=1.3" in seg)
        with open(os.path.join(RESULTS, "p10close-phaseb-serial.log"), "w") as fh:
            fh.write(b.serial())
    finally:
        srv.terminate()
        b.stop()
    print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)

if __name__ == "__main__":
    main()
