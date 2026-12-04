"""o231 guest smoke (streaming G1): the fMP4 parser (src/fmp4.c)
runs inside the guest via probe231 over /s1.m4s (an ffmpeg-made
AVC+AAC fragmented MP4 with per-moof sidx, default-base-is-moof).
Every number the probe prints is compared against the host-side
fmp4dump of the identical file (itself cross-checked against
ffprobe in the G1 host tests). Dev-self-test口径 (TCG)."""

import os, re, subprocess, sys, tempfile, time
import socket

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SCRATCH = os.path.expanduser("~/workspace/.scratch-o61/streaming-fmp4")
SAMPLE = os.path.join(SCRATCH, "samples", "s1.m4s")
TMP = tempfile.mkdtemp(prefix="longos419-o231-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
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
        "-device", "nvme,serial=LONGOSO231,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ]


def host_expected():
    """Run the host fmp4dump (built from the same tree sources) and
    extract the aggregates the guest probe must reproduce."""
    subprocess.check_call(["gcc", "-O1", "-Wall", "-I", os.path.join(ROOT, "src"),
                           "-o", f"{TMP}/fmp4dump",
                           os.path.join(HERE, "fmp4dump.c"),
                           os.path.join(ROOT, "src", "fmp4.c")])
    out = subprocess.check_output([f"{TMP}/fmp4dump", SAMPLE]).decode()
    exp = {"tracks": [], "tfirst": {}, "tsamples": {}}
    segs = samples = 0
    total_bytes = 0
    for line in out.splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "INIT":
            kv = dict(x.split("=", 1) for x in p[1:] if "=" in x)
            exp["init_len"] = int(kv["init_len"])
            exp["n_tracks"] = int(kv["tracks"])
        elif p[0] == "TRACK":
            kv = dict(x.split("=", 1) for x in p[2:] if "=" in x)
            exp["tracks"].append(kv)
        elif p[0] == "SEG":
            segs += 1
        elif p[0] == "ROLL":
            kv = dict(x.split("=", 1) for x in p[1:] if "=" in x)
            t = int(p[1][1:])
            exp["tsamples"][t] = exp["tsamples"].get(t, 0) + int(kv["n"])
            exp["tfirst"].setdefault(t, int(kv["first_off"]))
            samples += int(kv["n"])
            total_bytes += int(kv["bytes"])
    exp["segs"] = segs
    exp["samples"] = samples
    exp["bytes"] = total_bytes
    return exp


def main():
    exp = host_expected()
    print(f"host expected: {exp}", flush=True)
    # stage the sample where the maker's guarded hook picks it up
    subprocess.check_call(["cp", SAMPLE, "/tmp/fmp4s1.m4s"])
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
        b.type_text("lxrun /p231\n")
        check("P231_DONE", b.wait_for("P231 DONE", 420))
        s = b.serial()
        check("NO_FAIL", "P231 FAIL" not in s)
        m = re.search(r"P231 INIT tracks=(\d+) init_len=(\d+)", s)
        check("INIT", m and int(m.group(1)) == exp["n_tracks"]
              and int(m.group(2)) == exp["init_len"])
        for i, tk in enumerate(exp["tracks"]):
            pat = (rf"P231 TRACK {i} {tk['tag']} ts={tk['ts']} w={tk['w']} "
                   rf"h={tk['h']} ch={tk['ch']} sr={tk['sr']} cfg={re.escape(tk['cfg'])}")
            check(f"TRACK{i}", re.search(pat, s) is not None)
            check(f"TFIRST{i}", f"P231 TFIRST {i} {exp['tfirst'][i]}" in s)
            check(f"TSAMPLES{i}", f"P231 TSAMPLES {i} {exp['tsamples'][i]}" in s)
        check("TOTAL", f"P231 TOTAL segs={exp['segs']} samples={exp['samples']} "
                       f"bytes={exp['bytes']}" in s)
        check("NO_TRIPLE", "triple" not in s.lower())
    finally:
        b.stop()
    print(f"O231 RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
