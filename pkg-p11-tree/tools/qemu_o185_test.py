#!/usr/bin/env python3
"""o185: IndexedDB basic.
Modes:
  idb-basic   : fresh disk; boot1 runs /idb.html (open/put/get/delete/
                getAll/count/add-dup/no-key); boot2 reads back via
                /idb-read.html (2 records survive).
  idb-quota   : fresh disk; boot1 runs /idb-quota.html (31 x 256 KiB values
                succeed, 32nd rejects QuotaExceededError); boot2 reads back
                31 records via /idb-readq.html.
  idb-corrupt : takes a disk with a valid /IDB/*.IDB file (argv[2], produced
                by idb-basic); corrupts the file via debugfs; boots once:
                fallback empty + writes work again.
Each boot reuses the same ext2-data.raw (QEMU killed between boots; ext2
writes go through to the image synchronously). Verdict: RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = sys.argv[1] if len(sys.argv) > 1 else "idb-basic"
BASE = os.path.expanduser(f"~/workspace/.scratch-o61/o185-{MODE}-state")
SITE = os.path.expanduser("~/workspace/.scratch-o61/o185-site")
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
             "-device", "nvme,serial=LONGOSO185,id=nv0",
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
        path = url.split("18501", 1)[1]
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


def idb_ls(disk):
    pf = part_file(disk)
    r = subprocess.run(["debugfs", "-R", "ls -l /IDB", pf],
                       capture_output=True, text=True)
    return r.stdout + r.stderr


def idb_file_names(disk):
    return re.findall(r"([0-9A-Fa-f]{32}\.IDB)", idb_ls(disk))


def wait_beacon(test, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if beacons(test):
            return True
        time.sleep(1)
    return False


def main():
    checks = []
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE  # maker staging must not land in /tmp
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL)
    time.sleep(1)
    B = "http://10.0.2.2:18501"
    try:
        if MODE in ("idb-basic", "idb-quota"):
            subprocess.check_call(
                ["python3", os.path.join(HERE, "make_uefi_disk.py"),
                 "--efi", EFI, "--out", f"{BASE}/boot.raw"],
                stdout=subprocess.DEVNULL)
            subprocess.check_call(
                ["python3", os.path.join(HERE, "make_ext2_root.py"),
                 "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
            disk = f"{BASE}/ext2-data.raw"
        else:  # idb-corrupt
            src = sys.argv[2]
            shutil.copy(src, f"{BASE}/ext2-data.raw")
            disk = f"{BASE}/ext2-data.raw"
            subprocess.check_call(
                ["python3", os.path.join(HERE, "make_uefi_disk.py"),
                 "--efi", EFI, "--out", f"{BASE}/boot.raw"],
                stdout=subprocess.DEVNULL)
            names = idb_file_names(disk)
            print("pre-corrupt /IDB files:", names, flush=True)
            if len(names) != 1:
                raise SystemExit(f"expected exactly 1 IDB file, got {names}")
            fn = names[0]
            with open("/tmp/o185-garbage.bin", "wb") as f:
                f.write(b"\xAA" * 64)
            pf = part_file(disk)
            r = subprocess.run(["debugfs", "-w", "-R", f"rm /IDB/{fn}", pf],
                               capture_output=True, text=True)
            print(f"corrupt rm {fn}: rc={r.returncode}", flush=True)
            r = subprocess.run(["debugfs", "-w", "-R",
                                f"write /tmp/o185-garbage.bin /IDB/{fn}", pf],
                               capture_output=True, text=True)
            print(f"corrupt {fn}: rc={r.returncode}", flush=True)
            part_writeback(disk)
            pf2 = part_file(disk)
            out = f"{BASE}/corrupt-preboot.bin"
            subprocess.run(["debugfs", "-R", f"dump /IDB/{fn} {out}", pf2],
                           capture_output=True)
            data = open(out, "rb").read()
            ok = len(data) == 64 and data == b"\xAA" * 64
            print(f"corrupt verify {fn}: size={len(data)} "
                  f"old-magic-gone={b'IDB1' not in data[:4]} ok={ok}",
                  flush=True)
            checks.append(ok)
            print("pre-boot /IDB:", idb_ls(disk).replace("\n", " | "),
                  flush=True)

        if MODE == "idb-basic":
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                print("B1 nav /idb.html:", b1.nav(f"{B}/idb.html"), flush=True)
                checks.append(wait_beacon("idb", 120))
                print("B1 beacon idb:", beacons("idb")[-1] if beacons("idb") else "none",
                      flush=True)
                s1 = b1.serial()
                checks.append("[IDB] load no file, empty" in s1)
                checks.append("[IDB] save ok" in s1)
                print("B1 idb lines:",
                      "[IDB] load no file, empty" in s1,
                      "[IDB] save ok" in s1, flush=True)
            finally:
                b1.stop()
            names = idb_file_names(disk)
            print("disk /IDB after boot1:", names, flush=True)
            checks.append(len(names) == 1)
            b2 = Boot("boot2", disk)
            try:
                checks.append(b2.open_browser())
                print("B2 nav /idb-read.html:", b2.nav(f"{B}/idb-read.html"), flush=True)
                checks.append(wait_beacon("idbread", 120))
                print("B2 beacon idbread:",
                      beacons("idbread")[-1] if beacons("idbread") else "none",
                      flush=True)
                s2 = b2.serial()
                checks.append("[IDB] load ok n=00000002" in s2)
                print("B2 load-ok-n2:", "[IDB] load ok n=00000002" in s2, flush=True)
                st = stk_max(s2)
                print(f"B2 STK max: 0x{st:x}", flush=True)
                checks.append(st < 0x18000)
                hc = halt_count(s1) + halt_count(s2)
                print("halt signatures (both boots):", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b2.stop()

        elif MODE == "idb-quota":
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                print("B1 nav /idb-quota.html:",
                      b1.nav(f"{B}/idb-quota.html", budget=120), flush=True)
                checks.append(wait_beacon("idbquota", 900))
                qb = beacons("idbquota")
                print("B1 beacon idbquota:", qb[-1] if qb else "none", flush=True)
                checks.append(bool(qb) and "ok31_rej1" in qb[-1]
                              and qb[-1].rstrip().endswith("_pass"))
                s1 = b1.serial()
                print("B1 [IDB] lines:",
                      [l for l in s1.splitlines() if "[IDB]" in l][-3:],
                      flush=True)
            finally:
                b1.stop()
            print("disk /IDB after boot1:", idb_ls(disk).replace("\n", " | "),
                  flush=True)
            b2 = Boot("boot2", disk)
            try:
                checks.append(b2.open_browser())
                print("B2 nav /idb-readq.html:", b2.nav(f"{B}/idb-readq.html"), flush=True)
                checks.append(wait_beacon("idbquotaread", 180))
                print("B2 beacon idbquotaread:",
                      beacons("idbquotaread")[-1] if beacons("idbquotaread") else "none",
                      flush=True)
                s2 = b2.serial()
                checks.append("[IDB] load ok n=0000001F" in s2)
                print("B2 load-ok-n31:", "[IDB] load ok n=0000001F" in s2, flush=True)
                st = stk_max(s2)
                print(f"B2 STK max: 0x{st:x}", flush=True)
                checks.append(st < 0x18000)
                hc = halt_count(s1) + halt_count(s2)
                print("halt signatures (both boots):", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b2.stop()

        else:  # idb-corrupt
            b1 = Boot("boot1", disk)
            try:
                checks.append(b1.open_browser())
                print("B1 nav /idb-corrupt.html:",
                      b1.nav(f"{B}/idb-corrupt.html"), flush=True)
                checks.append(wait_beacon("idbcorrupt", 120))
                print("B1 beacon idbcorrupt:",
                      beacons("idbcorrupt")[-1] if beacons("idbcorrupt") else "none",
                      flush=True)
                s1 = b1.serial()
                checks.append("[IDB] load corrupt, empty" in s1)
                print("B1 corrupt line:", "[IDB] load corrupt, empty" in s1,
                      flush=True)
                st = stk_max(s1)
                print(f"B1 STK max: 0x{st:x}", flush=True)
                checks.append(st < 0x18000)
                hc = halt_count(s1)
                print("halt signatures:", hc, flush=True)
                checks.append(hc == 0)
            finally:
                b1.stop()
            print("disk /IDB after corrupt-boot:",
                  idb_ls(disk).replace("\n", " | "), flush=True)
            fn = idb_file_names(disk)[0]
            pf3 = part_file(disk)
            out = f"{BASE}/corrupt-postboot.bin"
            subprocess.run(["debugfs", "-R", f"dump /IDB/{fn} {out}", pf3],
                           capture_output=True)
            data = open(out, "rb").read()
            print(f"postboot {fn}: size={len(data)} magic={data[:4]} "
                  f"contains-fresh={b'fresh' in data}", flush=True)
            checks.append(data[:4] == b"IDB1" and b"fresh" in data)

        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
