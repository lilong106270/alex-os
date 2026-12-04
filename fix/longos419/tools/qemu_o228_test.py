"""o228 acceptance (o120 long tail): PATH_MAX-wide paths and FIFO
blocking-open rendezvous. probe228 builds a 234-level tree (absolute
path ~3984 chars) and exercises the absolute form end to end
(create/read/stat/rename/readlink/getcwd/exec/unlink), checks
ENAMETOOLONG for a >4096 total and a >255 component, then runs the
FIFO suite: blocking-open rendezvous in both orders, ENXIO for a
nonblocking writer with no reader, EOF on an empty nonblocking read,
EPIPE after the reader leaves, and poll POLLOUT honesty on a full
pipe. Verdicts are the probe's own P228 lines on serial."""
import os, subprocess, sys, tempfile, time
import socket

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o228-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
checks = []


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
        "-device", "nvme,serial=LONGOSO227,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def main():
    # keep the root build small: the LTP stage hook copies only what
    # order.txt names; p228 rides the maker's own probe hook.
    stage_order = os.path.expanduser("~/workspace/.scratch-o61/ltp-stage/order.txt")
    saved = open(stage_order).read()
    open(stage_order, "w").write("access01\n")
    try:
        subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                               "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                               "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
        subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                               "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    finally:
        open(stage_order, "w").write(saved)
    b = Boot(drives(), "i1")
    try:
        check("READY", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        b.type_text("lxrun /p228\n")
        check("P228_DONE", b.wait_for("P228 DONE", 420))
        s = b.serial()
        for name in ("BUILD-TREE", "LEAF-REL-CREATE", "PATH-ABS-OPEN", "PATH-ABS-STAT",
                     "PATH-ABS-RENAME", "PATH-READLINK", "PATH-GETCWD-EXACT",
                     "PATH-ABS-CREATE-COPY", "PATH-EXEC-WAIT", "EXEC-DEEP", "PATH-ABS-UNLINK",
                     "PATH-TOOLONG", "PATH-COMP-TOOLONG", "FIFO-MKFIFO",
                     "FIFO-RDV-READER", "FIFO-RDV-READER-PARENT",
                     "FIFO-RDV-WRITER", "FIFO-RDV-WRITER-PARENT",
                     "FIFO-ENXIO", "FIFO-NBREAD-EOF", "FIFO-EPIPE",
                     "FIFO-POLL-FULL", "FIFO-POLL-DRAINED"):
            check(name, f"P228 {name}: PASS" in s)
        check("NO_TRIPLE", "triple" not in s.lower())
    finally:
        b.stop()
    print(f"O228 RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
