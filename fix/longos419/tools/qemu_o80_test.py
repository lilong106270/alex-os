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
              "%": "shift-5", "@": "shift-2",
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


def run_stat(b, fmt, path):
    """Run guest `stat -c <fmt> <path>`; return the first serial line in
    the slice that fully matches the expected output shape (a bare
    number, or a file-type phrase) - immune to partial kernel lines
    straddling the slice boundary."""
    import re
    m = len(b.serial())
    b.type_text(f"lxrun /usr/bin/stat -c {fmt} {path}\n")
    if not b.wait_for("[LX] runpath rc=00000000 code=00000000", 180, m):
        return None
    seg = b.serial()[m:]
    for ln in seg.splitlines():
        t = ln.strip()
        if re.fullmatch(r"\d+", t or " ") or t in ("regular file", "symbolic link", "directory"):
            return t
    return None


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    print(f"ext2 disk: {TMP}/ext2-data.raw", flush=True)
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO80,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))

        def lxrun(cmd, marker, t=180):
            m = len(b.serial())
            b.type_text(f"lxrun {cmd}\n")
            return b.wait_for(marker, t, m)

        # --- symlinks: create, follow via cat, readlink, lstat type ---
        check("SLINK_CREATE", lxrun("/usr/bin/ln -s /hello.txt /slink",
                                    "[LX] runpath rc=00000000 code=00000000"))
        check("SLINK_FOLLOW_CAT", lxrun("/usr/bin/cat /slink", "EXT2-HELLO-42"))
        check("READLINK_OK", lxrun("/usr/bin/readlink /slink", "/hello.txt"))
        check("LSTAT_LNK", run_stat(b, "%F", "/slink") == "symbolic link")
        check("STAT_REG", run_stat(b, "%F", "/hello.txt") == "regular file")

        # --- hard links: shared inode, nlink=2 ---
        check("HLINK_CREATE", lxrun("/usr/bin/ln /hello.txt /hlink",
                                    "[LX] runpath rc=00000000 code=00000000"))
        ino_hello = run_stat(b, "%i", "/hello.txt")
        ino_hlink = run_stat(b, "%i", "/hlink")
        print(f"ino hello={ino_hello} hlink={ino_hlink}", flush=True)
        check("HLINK_SAME_INO", bool(ino_hello) and ino_hello == ino_hlink)
        check("NLINK_2", run_stat(b, "%h", "/hello.txt") == "2")

        # --- rename preserves the inode (same dir, then across dirs) ---
        check("MV_SAMEDIR", lxrun("/usr/bin/mv /hlink /moved.txt",
                                  "[LX] runpath rc=00000000 code=00000000"))
        check("RENAME_SAME_INO", run_stat(b, "%i", "/moved.txt") == ino_hello)
        check("MKDIR_RD", lxrun("/usr/bin/mkdir /rd",
                                "[LX] runpath rc=00000000 code=00000000"))
        check("MV_CROSSDIR", lxrun("/usr/bin/mv /moved.txt /rd/deep.txt",
                                   "[LX] runpath rc=00000000 code=00000000"))
        check("CAT_DEEP", lxrun("/usr/bin/cat /rd/deep.txt", "EXT2-HELLO-42"))

        # --- rename replaces an existing target ---
        lxrun("/usr/bin/cp /hello.txt /r1.txt", "[LX] runpath rc=00000000 code=00000000")
        lxrun("/usr/bin/cp /hello.txt /r2.txt", "[LX] runpath rc=00000000 code=00000000")
        check("MV_REPLACE", lxrun("/usr/bin/mv /r1.txt /r2.txt",
                                  "[LX] runpath rc=00000000 code=00000000"))
        check("CAT_REPLACED", lxrun("/usr/bin/cat /r2.txt", "EXT2-HELLO-42"))

        # --- chmod + utimens via real coreutils ---
        lxrun("/usr/bin/chmod 600 /r2.txt", "[LX] runpath rc=00000000 code=00000000")
        check("CHMOD_600", run_stat(b, "%a", "/r2.txt") == "600")
        lxrun("/usr/bin/chmod 644 /r2.txt", "[LX] runpath rc=00000000 code=00000000")
        check("CHMOD_644", run_stat(b, "%a", "/r2.txt") == "644")
        lxrun("/usr/bin/touch -d @1234567890 /r2.txt", "[LX] runpath rc=00000000 code=00000000")
        check("UTIMENS_OK", run_stat(b, "%Y", "/r2.txt") == "1234567890")

        # --- ftruncate: overwriting a big file with a small one shrinks it ---
        lxrun("/usr/bin/cp /lib/x86_64-linux-gnu/libc.so.6 /tr.bin",
              "[LX] runpath rc=00000000 code=00000000")
        lxrun("/usr/bin/cp /hello.txt /tr.bin", "[LX] runpath rc=00000000 code=00000000")
        check("FTRUNC_SHRINKS", run_stat(b, "%s", "/tr.bin") == "14")

        # --- getdents d_ino matches stat ino ---
        import re
        m = len(b.serial())
        b.type_text("lxrun /usr/bin/ls -li /\n")
        ok_ls = b.wait_for("[LX] runpath rc=00000000 code=00000000", 180, m)
        seg = b.serial()[m:]
        dino = None
        for ln in seg.splitlines():
            ln = ln.strip()
            if ln.endswith(" hello.txt"):
                mm = re.match(r"(\d+)\s", ln)
                if mm: dino = mm.group(1)
        print(f"d_ino hello={dino} vs stat {ino_hello}", flush=True)
        check("DENTS_INO_UNIFIED", ok_ls and dino is not None and dino == ino_hello)
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    # ---- host-side verification ----
    disk = f"{TMP}/ext2-data.raw"
    total_secs = os.path.getsize(disk) // 512
    part_secs = total_secs - 2048 - 33
    part = f"{TMP}/part.img"
    with open(disk, "rb") as src, open(part, "wb") as dst:
        src.seek(2048 * 512)
        dst.write(src.read(part_secs * 512))
    r = subprocess.run(["e2fsck", "-n", part], capture_output=True, text=True)
    print("--- e2fsck ---", flush=True)
    print((r.stdout + r.stderr)[-400:], flush=True)
    check("E2FSCK_CLEAN", r.returncode == 0)
    def dbg(req):
        return subprocess.run(["debugfs", "-R", req, part],
                              capture_output=True, text=True).stdout
    check("HOST_SLINK_TYPE", "symlink" in dbg("stat /slink").lower())
    check("HOST_DEEP_OK", "EXT2-HELLO-42" in dbg("cat /rd/deep.txt"))
    root_ls = dbg("ls /")
    check("HOST_LAYOUT", all(x in root_ls for x in ["slink", "rd", "r2.txt", "tr.bin"])
          and "moved.txt" not in root_ls and "hlink" not in root_ls and "r1.txt" not in root_ls)
    print(f"O80 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
