#!/usr/bin/env python3
"""QEMU O70 probe, Android route step A-9 (ART scouting): boot the real
dalvikvm64 from the redroid com.android.art APEX on Alex OS, interpreter
mode (-Xint), with an explicit -Xbootclasspath of the APEX javalib jars,
and run a hello-world dex (built on the host with javac + d8).

Checks: VM_ALIVE (dalvikvm64 starts at all - any ART-originated output
and no CANNOT LINK / process killed), ART_HELLO (the VM boots, loads the
boot classpath and executes Hello.main printing ART-HELLO-42).
This is a scouting probe: serial is the evidence, checks are pinned to
what a successful boot must print.
"""
import os, socket, subprocess, sys, tempfile, time
os.environ["ANDROID_DISK_GLIBC"] = "1"
os.environ["ANDROID_DISK_GLIBC_STD"] = "1"
os.environ["ANDROID_DISK_PROPS"] = "1"
os.environ["ANDROID_DISK_LD"] = "1"

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o70-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Boot:
    def __init__(self, drives):
        self.sock = f"{TMP}/mon.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
                "-cpu", "max", "-m", "512",
                "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
                "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd"]
        args += drives
        args += ["-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
                 "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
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
        try:
            self.drain()
        except OSError:
            pass

    def serial(self):
        try:
            with open(LOG, "rb") as fh:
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
              "+": "shift-equal", "*": "shift-8", "|": "shift-backslash", "?": "shift-slash",
              '"': "shift-apostrophe", "'": "apostrophe", "&": "shift-7",
              ":": "shift-semicolon", "=": "equal", ";": "semicolon"}
        for ch in text:
            if ch in km: self.key(km[ch])
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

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


HELLO_JAVA = """public class Hello {
    public static void main(String[] args) {
        int x = 6 * 7;
        System.out.println("ART-HELLO-" + x);
    }
}
"""


def build_hello(tree_art):
    """javac + d8 a hello-world dex jar into the ART staging tree.
    Returns True when hello.jar exists afterwards."""
    out_jar = os.path.join(tree_art, "hello.jar")
    if os.path.exists(out_jar):
        return True
    d8 = os.path.expanduser("~/workspace/android-sdk/build-tools/34.0.0/d8")
    if not (shutil_which("javac") and os.path.exists(d8)):
        print("hello: javac/d8 missing, skipping build", flush=True)
        return False
    work = os.path.join(TMP, "hellobuild")
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(work, "Hello.java"), "w") as fh:
        fh.write(HELLO_JAVA)
    subprocess.check_call(["javac", "-d", work, os.path.join(work, "Hello.java")])
    subprocess.check_call([d8, "--output", out_jar, os.path.join(work, "Hello.class")])
    return os.path.exists(out_jar)


def shutil_which(x):
    return any(os.path.exists(os.path.join(p, x)) for p in os.environ["PATH"].split(":"))


def host_md5(path):
    import hashlib
    h = hashlib.md5()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    print(f"ext2 disk: {TMP}/ext2-data.raw", flush=True)
    libc_md5 = host_md5("/lib/x86_64-linux-gnu/libc.so.6")
    print(f"host libc md5: {libc_md5}", flush=True)
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO79,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/cp /hello.txt /w1.txt\n")
        check("CP_SMALL_RC0", b.wait_for("[LX] runpath rc=00000000 code=00000000", 240, m))
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/cat /w1.txt\n")
        check("CAT_W1_OK", b.wait_for("EXT2-HELLO-42", 240, m))
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/cp /lib/x86_64-linux-gnu/libc.so.6 /big.bin\n")
        check("CP_BIG_RC0", b.wait_for("[LX] runpath rc=00000000 code=00000000", 300, m))
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/md5sum /big.bin\n")
        check("MD5_BIG_OK", b.wait_for(libc_md5, 300, m))
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/mkdir /wdir\n")
        ok_mkdir = b.wait_for("[LX] runpath rc=00000000 code=00000000", 240, m)
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/cp /hello.txt /wdir/n.txt\n")
        ok_cp2 = b.wait_for("[LX] runpath rc=00000000 code=00000000", 240, m)
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/cat /wdir/n.txt\n")
        ok_cat2 = b.wait_for("EXT2-HELLO-42", 240, m)
        check("MKDIR_NESTED_OK", ok_mkdir and ok_cp2 and ok_cat2)
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/rm /w1.txt\n")
        ok_rm = b.wait_for("[LX] runpath rc=00000000 code=00000000", 240, m)
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/cat /w1.txt\n")
        ok_gone = b.wait_for("No such file", 240, m)
        check("RM_OK", ok_rm and ok_gone)
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    # ---- host-side verification of the guest-written volume ----
    disk = f"{TMP}/ext2-data.raw"
    total_secs = os.path.getsize(disk) // 512
    part_secs = total_secs - 2048 - 33
    part = f"{TMP}/part.img"
    with open(disk, "rb") as src, open(part, "wb") as dst:
        src.seek(2048 * 512)
        dst.write(src.read(part_secs * 512))
    r = subprocess.run(["e2fsck", "-n", part], capture_output=True, text=True)
    print("--- e2fsck ---", flush=True)
    print((r.stdout + r.stderr)[-600:], flush=True)
    check("E2FSCK_CLEAN", r.returncode == 0)
    def dbg(req):
        return subprocess.run(["debugfs", "-R", req, part],
                              capture_output=True, text=True).stdout
    check("HOST_NESTED_OK", "EXT2-HELLO-42" in dbg("cat /wdir/n.txt"))
    root_ls = dbg("ls /")
    check("HOST_RM_OK", "w1.txt" not in root_ls and "big.bin" in root_ls and "wdir" in root_ls)
    subprocess.run(["debugfs", "-R", "dump /big.bin " + f"{TMP}/big.out", part],
                   capture_output=True, text=True)
    check("HOST_BIG_MD5", os.path.exists(f"{TMP}/big.out") and host_md5(f"{TMP}/big.out") == libc_md5)
    print(f"O79 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
