#!/usr/bin/env python3
"""QEMU o99 probe (online updater, dual slot): five boots on the SAME
disks. Boot1 (tag=base) stages the v2 update over guest HTTP from a
host server; boot2 must come up on slot B with tag=v2 and commit it;
boots 2 then stages a NOCOMMIT 'bad' kernel into slot A; boots 3/4 run
it (tries=1/2, never commits); boot5 must roll back to slot B / v2.
Staged kernel images are read from $LONGOS_O99_SRV/{v2,bad}/KERNEL.EFI
(build them with ALEXOS_TAG / ALEXOS_NOCOMMIT beforehand)."""
import hashlib, os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o99-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
SRV = os.environ.get("LONGOS_O99_SRV", os.path.expanduser("~/workspace/.scratch-o61/o99-srv"))
checks = []


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


PORT = free_port()   # a fixed port once let a stale debug server poison a whole run


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self, drives, tag):
        self.log = f"{TMP}/serial-{tag}.log"
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "max", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd"]
        args += drives
        args += ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
                 "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
                 "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"]
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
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

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        km = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
              "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
              "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
              "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
              "&": "shift-7", "%": "shift-5", "@": "shift-2",
              ":": "shift-semicolon", "=": "equal", ";": "semicolon"}
        for ch in text:
            if ch in km: self.key(km[ch])
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def run_typed(self, text, marker, timeout):
        for _ in range(2):
            m = len(self.serial())
            self.type_text(text + "\n")
            if self.wait_for(marker, timeout, m):
                return True
        return False

    def stop(self):
        self.cmd("quit", 0.5)
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.terminate()
            try:
                self.p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.p.kill()


def drives():
    return [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO99,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def main():
    for sub, ver in (("v2", "v2"), ("bad", "bad")):
        kpath = os.path.join(SRV, sub, "KERNEL.EFI")
        data = open(kpath, "rb").read()
        with open(os.path.join(SRV, sub, "UPDATE.TXT"), "w") as fh:
            fh.write(f"ver={ver}\nsize={len(data)}\nsha256={hashlib.sha256(data).hexdigest()}\n")
    httpd = subprocess.Popen(["python3", "-m", "http.server", str(PORT),
                              "--directory", SRV, "--bind", "0.0.0.0"],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok_port = False
    for _ in range(50):
        try:
            c = socket.create_connection(("127.0.0.1", PORT), timeout=1); c.close(); ok_port = True; break
        except OSError:
            time.sleep(0.3)
    if not ok_port:
        print("SERVER DID NOT BIND", flush=True)
        return 1
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    logs = []
    try:
        b = Boot(drives(), "b1"); logs.append(b)
        check("B1_READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        check("B1_TAG_BASE", "[BOOT] tag=base" in b.serial())
        check("B1_STAGE_V2", b.run_typed(f"update http://10.0.2.2:{PORT}/v2", "[UPDATE] staged slot=B ver=v2", 900))
        check("B1_STATUS_PEND", b.run_typed("update", "[UPDATE] status cur=A pend=B", 120))
        b.stop()

        b = Boot(drives(), "b2"); logs.append(b)
        check("B2_READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        s2 = b.serial()
        check("B2_CHOSEN_B", "[SLOTBOOT] chosen=B" in s2)
        check("B2_TAG_V2", "[BOOT] tag=v2" in s2)
        check("B2_COMMIT", "[UPDATE] committed slot=B" in s2)
        check("B2_STAGE_BAD", b.run_typed(f"update http://10.0.2.2:{PORT}/bad", "[UPDATE] staged slot=A ver=bad", 900))
        b.stop()

        b = Boot(drives(), "b3"); logs.append(b)
        check("B3_READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        s3 = b.serial()
        check("B3_CHOSEN_A_T1", "[SLOTBOOT] chosen=A" in s3 and "tries=1" in s3)
        check("B3_TAG_BAD", "[BOOT] tag=bad" in s3)
        check("B3_NOCOMMIT", "[UPDATE] commit disabled" in s3)
        b.stop()

        b = Boot(drives(), "b4"); logs.append(b)
        check("B4_READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        s4 = b.serial()
        check("B4_CHOSEN_A_T2", "[SLOTBOOT] chosen=A" in s4 and "tries=2" in s4)
        check("B4_TAG_BAD", "[BOOT] tag=bad" in s4)
        b.stop()

        b = Boot(drives(), "b5"); logs.append(b)
        check("B5_READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        s5 = b.serial()
        check("B5_ROLLBACK", "ROLLEDBACK" in s5 and "[SLOTBOOT] chosen=B" in s5)
        check("B5_TAG_V2", "[BOOT] tag=v2" in s5)
        b.stop()
        check("NO_TRIPLE", all("triple" not in x.serial().lower() for x in logs))
    finally:
        httpd.terminate()
    print(f"O99 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
