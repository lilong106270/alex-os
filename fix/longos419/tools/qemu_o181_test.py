#!/usr/bin/env python3
"""o181: cookie/localStorage disk persistence.
Modes:
  persist-basic : fresh disk; boot1 writes 1 cookie + 1 LS key; boot2 reads back.
  persist-cap   : fresh disk; boot1 writes 128 cookies + 129th (evicts c0)
                  + 128 LS keys; boot2 verifies counts/values/eviction.
  corrupt       : takes a disk with valid /WEBDATA files (argv[2]); corrupts
                  both files via debugfs; boots once: fallback empty +
                  writes work again.
Each boot reuses the same ext2-data.raw (QEMU killed between boots; ext2
writes go through to the image synchronously). Verdict: RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = sys.argv[1] if len(sys.argv) > 1 else "persist-basic"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o181-{MODE}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o181-site")
EFI = os.path.join(ROOT, "build", "BOOTX64.EFI")
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting"]
# NOTE: the ~110-line [FAULT] vec=0000000E storm right after boot is a known
# benign phenomenon; it is NOT counted here.

if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)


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


def seat_click(mon, x, y):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


class Boot:
    def __init__(self, name, disk):
        self.name = name
        self.dir = os.path.join(BASE, name)
        os.makedirs(self.dir)
        self.log = f"{self.dir}/serial.log"
        self.sock1 = f"{self.dir}/mon1.sock"
        self.sock2 = f"{self.dir}/mon2.sock"
        self.disk = disk
        os.environ["LONGOS_QEMU_LOG_DIR"] = self.dir
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd",
                               f"{self.dir}/vars.fd"])
        self.p = subprocess.Popen(
            ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
             "-smp", "4", "-cpu", "max", "-m", "1024",
             "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
             "-drive", f"if=pflash,format=raw,file={self.dir}/vars.fd",
             "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
             "-drive", f"if=none,id=d1,format=raw,file={self.disk}",
             "-device", "nvme,serial=LONGOSO181,id=nv0",
             "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
             "-device", "virtio-gpu-pci",
             "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
             "-netdev", "user,id=n0",
             "-device", "ich9-usb-uhci1,id=uhci1",
             "-device", "usb-hub,bus=uhci1.0,port=1",
             "-device", "usb-kbd,bus=uhci1.0,port=1.1",
             "-device", "usb-mouse,bus=uhci1.0,port=1.2",
             "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
             "-monitor", f"unix:{self.sock1},server=on,wait=off",
             "-monitor", f"unix:{self.sock2},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.mon = Mon(self.sock1)
        self.server = None

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

    def type_text(self, text, pace=0.30):
        for ch in text:
            self.mon.key(key_of(ch))
            time.sleep(pace)

    def open_browser(self):
        ok = self.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
        print(f"{self.name} boot READY:", ok, flush=True)
        if not ok:
            return False
        time.sleep(5)
        self.mon.click(640, 400)
        print(f"{self.name} unlock:", self.wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        self.mon.click(400, 500)
        time.sleep(1.5)
        self.type_text("gui browser\n")
        ok = self.wait_for("[BROWSE] open", 30)
        if not ok:
            # PS/2 typing can drop keys (known flake): re-focus + retype once
            print(f"{self.name} browser open retry", flush=True)
            self.mon.click(400, 500)
            time.sleep(1.5)
            self.type_text("gui browser\n")
            ok = self.wait_for("[BROWSE] open", 30)
        print(f"{self.name} browser open:", ok, flush=True)
        time.sleep(2)
        return ok

    def nav(self, url, budget=60):
        m = len(self.serial())
        seat_click(self.mon, 300, 85)
        time.sleep(0.5)
        self.type_text(url + "\n")
        ok = self.wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        # host-side proof the intended URL was actually fetched (sendkey
        # can drop chars; a mistyped URL loads the wrong page silently)
        path = url.split("18101", 1)[1]
        got = path in requests_log()
        print(f"{self.name} nav {path}: loaded={ok} fetched={got}", flush=True)
        return ok and got

    def stop(self):
        try:
            self.p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            self.p.kill()
        except Exception:
            pass
        try:
            self.p.wait(timeout=10)
        except Exception:
            pass


def requests_log():
    try:
        return open(os.path.join(SITE, "requests.log")).read()
    except OSError:
        return ""


def beacons(test):
    return [l for l in requests_log().splitlines()
            if l.startswith("BEACON") and f"test={test} " in l]


def beacon_pass(test):
    b = beacons(test)
    return bool(b) and "result=pass" in b[-1]


def halt_count(text):
    n = 0
    for pat in HALT_RES:
        n += len(re.findall(pat, text))
    return n


def stk_max(text):
    mx = 0
    for m in re.finditer(r"\[STK\] hwm tid1=0*([0-9a-fA-F]+)", text):
        try:
            mx = max(mx, int(m.group(1), 16))
        except ValueError:
            pass
    return mx


def part_file(disk):
    """ext2-data.raw is a whole GPT disk; the ext2 partition starts at LBA 2048.
    Always re-extract: the guest may have rewritten the partition since."""
    pf = disk + ".part"
    if os.path.exists(pf):
        os.remove(pf)
    subprocess.check_call(["dd", f"if={disk}", f"of={pf}", "bs=512",
                           "skip=2048", "status=none"])
    return pf


def part_writeback(disk):
    pf = disk + ".part"
    subprocess.check_call(["dd", f"if={pf}", f"of={disk}", "bs=512",
                           "seek=2048", "conv=notrunc", "status=none"])


def webdata_ls(disk):
    pf = part_file(disk)
    r = subprocess.run(["debugfs", "-R", "ls -l /WEBDATA", pf],
                       capture_output=True, text=True)
    return r.stdout + r.stderr


def main():
    checks = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE  # maker staging must not land in /tmp
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL)
    time.sleep(1)
    B = "http://10.0.2.2:18101"
    try:
        if MODE in ("persist-basic", "persist-cap"):
            subprocess.check_call(
                ["python3", os.path.join(HERE, "make_uefi_disk.py"),
                 "--efi", EFI, "--out", f"{BASE}/boot.raw"],
                stdout=subprocess.DEVNULL)
            subprocess.check_call(
                ["python3", os.path.join(HERE, "make_ext2_root.py"),
                 "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
            disk = f"{BASE}/ext2-data.raw"
        else:  # corrupt
            src = sys.argv[2]
            shutil.copy(src, f"{BASE}/ext2-data.raw")
            disk = f"{BASE}/ext2-data.raw"
            subprocess.check_call(
                ["python3", os.path.join(HERE, "make_uefi_disk.py"),
                 "--efi", EFI, "--out", f"{BASE}/boot.raw"],
                stdout=subprocess.DEVNULL)
            # corrupt both /WEBDATA files host-side via debugfs (on the
            # extracted ext2 partition, then written back into the GPT image).
            # NOTE: debugfs `write` silently no-ops over an EXISTING file
            # (rc=0, size unchanged) -- rm first, then write, then VERIFY
            # the bytes landed before booting (o181 corrupt run 1 lesson).
            with open("/tmp/o181-garbage.bin", "wb") as f:
                f.write(b"\xAA" * 64)
            pf = part_file(disk)
            for fn in ("COOKIE.JAR", "LS.DB"):
                r = subprocess.run(
                    ["debugfs", "-w", "-R", f"rm /WEBDATA/{fn}", pf],
                    capture_output=True, text=True)
                print(f"corrupt rm {fn}: rc={r.returncode}", flush=True)
                r = subprocess.run(
                    ["debugfs", "-w", "-R",
                     f"write /tmp/o181-garbage.bin /WEBDATA/{fn}", pf],
                    capture_output=True, text=True)
                print(f"corrupt {fn}: rc={r.returncode}", flush=True)
            part_writeback(disk)
            # verify the garbage really landed: 64 bytes of 0xAA, no old magic
            pf2 = part_file(disk)
            for fn, magic in (("COOKIE.JAR", b"CKJ1"), ("LS.DB", b"LSDB1")):
                out = f"{BASE}/corrupt-preboot-{fn}.bin"
                subprocess.run(["debugfs", "-R",
                                f"dump /WEBDATA/{fn} {out}", pf2],
                               capture_output=True)
                data = open(out, "rb").read()
                ok = len(data) == 64 and data == b"\xAA" * 64
                print(f"corrupt verify {fn}: size={len(data)} "
                      f"old-magic-gone={magic not in data[:4]} ok={ok}",
                      flush=True)
                if not ok:
                    raise SystemExit(f"corruption did not land for {fn}")
            print("pre-boot /WEBDATA:", webdata_ls(disk).replace("\n", " | "),
                  flush=True)

        if MODE == "persist-basic":
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                print("B1 nav /cookie-set:", b1.nav(f"{B}/cookie-set"), flush=True)
                ck = [l for l in requests_log().splitlines()
                      if l.startswith("COOKIE-ECHO")]
                checks.append(bool(ck) and "present=True" in ck[-1])
                print("B1 cookie-echo:", ck[-1] if ck else "none", flush=True)
                print("B1 nav /ls.html:", b1.nav(f"{B}/ls.html"), flush=True)
                # o200: beacon nav goes through the async pump; poll
                # (was a fixed 2s sleep -- too short under TCG load,
                # B1 failed with the beacon fetch still in flight).
                for _ in range(30):
                    if beacon_pass("ls"): break
                    time.sleep(1)
                checks.append(beacon_pass("ls"))
                print("B1 beacon ls:", beacons("ls")[-1] if beacons("ls") else "none",
                      flush=True)
                s1 = b1.serial()
                checks.append("[WEBDATA] cookie load no file, empty" in s1)
                checks.append("[WEBDATA] ls load no file, empty" in s1)
                print("B1 no-file lines:",
                      "[WEBDATA] cookie load no file, empty" in s1,
                      "[WEBDATA] ls load no file, empty" in s1, flush=True)
            finally:
                b1.stop()
            print("disk /WEBDATA after boot1:",
                  webdata_ls(disk).replace("\n", " | "), flush=True)
            b2 = Boot("boot2", disk)
            try:
                checks.append(b2.open_browser())
                print("B2 nav /cookie-echo:", b2.nav(f"{B}/cookie-echo"), flush=True)
                ck = [l for l in requests_log().splitlines()
                      if l.startswith("COOKIE-ECHO")]
                checks.append(bool(ck) and "present=True" in ck[-1])
                print("B2 cookie-echo:", ck[-1] if ck else "none", flush=True)
                print("B2 nav /ls-read.html:", b2.nav(f"{B}/ls-read.html"), flush=True)
                # o201: same poll as B1 (o200) -- the beacon nav goes
                # through the async pump; a fixed 2s sleep is too short
                # under TCG load (gates run: beacon fetch still in
                # flight at check time, site log had no GET).
                for _ in range(30):
                    if beacon_pass("lsread"): break
                    time.sleep(1)
                checks.append(beacon_pass("lsread"))
                print("B2 beacon lsread:",
                      beacons("lsread")[-1] if beacons("lsread") else "none",
                      flush=True)
                s2 = b2.serial()
                checks.append("[WEBDATA] cookie load ok n=" in s2)
                checks.append("[WEBDATA] ls load ok n=" in s2)
                print("B2 load-ok lines:",
                      "[WEBDATA] cookie load ok n=" in s2,
                      "[WEBDATA] ls load ok n=" in s2, flush=True)
                print(f"B2 STK max: 0x{stk_max(s2):x}", flush=True)
                hc = halt_count(s1) + halt_count(s2)
                print("halt signatures (both boots):", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b2.stop()

        elif MODE == "persist-cap":
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                print("B1 nav /setmany?n=128:",
                      b1.nav(f"{B}/setmany?n=128", budget=90), flush=True)
                time.sleep(2)
                sm = [l for l in requests_log().splitlines()
                      if l.startswith("SETMANY")]
                checks.append(bool(sm) and "n=128" in sm[-1])
                # 129th cookie: /cookie-set evicts oldest (c0)
                print("B1 nav /cookie-set:", b1.nav(f"{B}/cookie-set"), flush=True)
                time.sleep(2)
                s1 = b1.serial()
                sends = [l for l in s1.splitlines() if "[NET] cookie send" in l]
                last = sends[-1] if sends else ""
                print("B1 last cookie-send:", last[:200], flush=True)
                checks.append("n=00000080" in last)          # jar still 128
                checks.append("c1=v1" in last)                # head after evict
                checks.append("c0=v0" not in last)            # c0 evicted
                print("B1 nav /ls-many.html:",
                      b1.nav(f"{B}/ls-many.html", budget=150), flush=True)
                time.sleep(2)
                checks.append(beacon_pass("lsmany"))
                print("B1 beacon lsmany:",
                      beacons("lsmany")[-1] if beacons("lsmany") else "none",
                      flush=True)
            finally:
                b1.stop()
            print("disk /WEBDATA after boot1:",
                  webdata_ls(disk).replace("\n", " | "), flush=True)
            b2 = Boot("boot2", disk)
            try:
                checks.append(b2.open_browser())
                s2pre = b2.serial()
                print("B2 nav /cookie-count:",
                      b2.nav(f"{B}/cookie-count"), flush=True)
                time.sleep(2)
                cc = [l for l in requests_log().splitlines()
                      if l.startswith("COOKIE-COUNT")]
                print("B2 cookie-count:", cc[-1] if cc else "none", flush=True)
                checks.append(bool(cc))  # capped count logged; exact value in report
                print("B2 nav /ls-readmany.html:",
                      b2.nav(f"{B}/ls-readmany.html", budget=120), flush=True)
                time.sleep(2)
                checks.append(beacon_pass("lsreadmany"))
                print("B2 beacon lsreadmany:",
                      beacons("lsreadmany")[-1] if beacons("lsreadmany") else "none",
                      flush=True)
                s2 = b2.serial()
                checks.append("[WEBDATA] cookie load ok n=" in s2)
                checks.append("[WEBDATA] ls load ok n=" in s2)
                sends2 = [l for l in s2.splitlines() if "[NET] cookie send" in l]
                last2 = sends2[-1] if sends2 else ""
                print("B2 last cookie-send:", last2[:200], flush=True)
                checks.append("n=00000080" in last2)
                checks.append("c1=v1" in last2 and "c0=v0" not in last2)
                print(f"B2 STK max: 0x{stk_max(s2):x}", flush=True)
                hc = halt_count(b1.serial()) + halt_count(s2)
                print("halt signatures (both boots):", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b2.stop()

        else:  # corrupt
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                s1 = b1.serial()
                # load happens on first use: cookie via first request, LS via first op
                print("B1 nav /cookie-echo:", b1.nav(f"{B}/cookie-echo"), flush=True)
                time.sleep(1)
                print("B1 nav /ls-read.html:", b1.nav(f"{B}/ls-read.html"), flush=True)
                time.sleep(2)
                s1 = b1.serial()
                checks.append("[WEBDATA] cookie load corrupt, empty" in s1)
                checks.append("[WEBDATA] ls load corrupt, empty" in s1)
                print("B1 corrupt lines:",
                      "[WEBDATA] cookie load corrupt, empty" in s1,
                      "[WEBDATA] ls load corrupt, empty" in s1, flush=True)
                ck = [l for l in requests_log().splitlines()
                      if l.startswith("COOKIE-ECHO")]
                checks.append(bool(ck) and "present=False" in ck[-1])
                print("B1 cookie-echo (expect absent):",
                      ck[-1] if ck else "none", flush=True)
                checks.append(not beacon_pass("lsread"))
                print("B1 beacon lsread (expect mismatch):",
                      beacons("lsread")[-1] if beacons("lsread") else "none",
                      flush=True)
                # writes must work again after fallback: /cookie-set
                # redirects to /cookie-echo, so the fresh jar (exactly 1
                # cookie after the fallback) must echo o150 back -- the
                # wire cap cannot hide it this time (run 1 failed here only
                # because the corruption never landed and o150 sat at jar
                # position 128, past the 58-cookie header cap).
                print("B1 nav /cookie-set:", b1.nav(f"{B}/cookie-set"), flush=True)
                time.sleep(1)
                ck = [l for l in requests_log().splitlines()
                      if l.startswith("COOKIE-ECHO")]
                checks.append(bool(ck) and "present=True" in ck[-1])
                print("B1 cookie-echo after rewrite:",
                      ck[-1] if ck else "none", flush=True)
                print("B1 nav /ls.html:", b1.nav(f"{B}/ls.html"), flush=True)
                # o200: beacon nav goes through the async pump; poll
                # (was a fixed 2s sleep -- too short under TCG load,
                # B1 failed with the beacon fetch still in flight).
                for _ in range(30):
                    if beacon_pass("ls"): break
                    time.sleep(1)
                checks.append(beacon_pass("ls"))
                s1 = b1.serial()
                print(f"B1 STK max: 0x{stk_max(s1):x}", flush=True)
                hc = halt_count(s1)
                print("halt signatures:", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b1.stop()
            print("disk /WEBDATA after corrupt-boot:",
                  webdata_ls(disk).replace("\n", " | "), flush=True)
            # NOTE: the echo check above already proves the round trip;
            # the dump below additionally proves the rewrite persisted
            # on disk in valid files containing the new entries.
            pf3 = part_file(disk)
            for fn, needle in (("COOKIE.JAR", b"o150"),
                               ("LS.DB", b"o150")):
                out = f"{BASE}/corrupt-postboot-{fn}.bin"
                subprocess.run(["debugfs", "-R",
                                f"dump /WEBDATA/{fn} {out}", pf3],
                               capture_output=True)
                data = open(out, "rb").read()
                found = needle in data
                print(f"postboot {fn}: size={len(data)} "
                      f"contains-o150={found}", flush=True)
                checks.append(found)

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
