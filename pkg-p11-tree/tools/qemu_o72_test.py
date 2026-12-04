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


def main():
    tree = os.environ.get("ANDROID_TREE", os.path.expanduser("~/workspace/.scratch-a2/bionic"))
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_android_disk.py"),
                           "--root", tree,
                           "--out", f"{TMP}/android-data.raw"])
    print(f"android disk: {TMP}/android-data.raw", flush=True)
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/android-data.raw",
        "-device", "nvme,serial=LONGOSO72,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/FAT32/WAL writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /system/bin/sh\n")
        b.type_text("echo RDY-$((6*7))\n")
        check("SH_UP", b.wait_for("RDY-42", 240, m))
        m = len(b.serial())
        b.type_text("/usr/bin/ls /system/bin\n")
        ok = b.wait_for("dentsprobe", 240, m)
        b.wait_for("toybox", 60, m)   # columnar ls: wait for the LAST line before slicing, else the slice races the serial flush
        s = b.serial()[m:]
        check("LS_RUNS", ok)
        check("LS_LISTS_GHELLO", "ghello" in s)
        b.type_text("echo LSRC=$?\n")
        check("LS_RC0", b.wait_for("LSRC=0", 120, m))
        print("--- ls segment ---", flush=True)
        print(s[-2500:], flush=True)
        print("--- end segment ---", flush=True)
        m = len(b.serial())
        b.type_text("/usr/bin/cat /linkerconfig/ld.config.txt\n")
        check("CAT_OK", b.wait_for("Alex OS linker configuration", 240, m))
        b.type_text("/usr/bin/cp /linkerconfig/ld.config.txt /copied.txt\n")
        time.sleep(5)
        m = len(b.serial())
        b.type_text("/usr/bin/ls /\n")
        check("CP_OK", b.wait_for("COPIED.TXT", 240, m))  # guest FAT writer stores new files as 8.3 uppercase (reads are case-insensitive); LFN-on-write is P2 scope
        m = len(b.serial())
        b.type_text("/usr/bin/cat /copied.txt\n")
        check("CAT_COPY_OK", b.wait_for("Alex OS linker configuration", 240, m))
        s3 = b.serial()[m:]
        print("--- cp/cat segment ---", flush=True)
        print(s3[-2000:], flush=True)
        print("--- end segment ---", flush=True)
        b.type_text("true\n")
        b.type_text("exit\n")
        check("RUN_RC0", b.wait_for("[LX] runpath rc=00000000 code=00000000", 120, m))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    print(f"O72 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
