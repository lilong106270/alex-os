#!/usr/bin/env python3
"""LongOS O5 acceptance: user-space thickening.

Boots the current build, enters the ring-3 ush via the kernel shell and
verifies: shell variables + ${} expansion, single/double quotes, $? exit
status, glob expansion, ls -l mode display, the chmod syscall end to end
(444 -> write/rm refused, read ok, +w restores), and getrandom via the
rand builtin. Everything is asserted on the serial log (the desktop tty
mirrors there). Prints PASS/FAIL per check and exits non-zero on failure.
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOGDIR = os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp")
TMP = tempfile.mkdtemp(prefix="longos419-o5-", dir=LOGDIR)
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"],
                      stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"],
                      stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
LOG = f"{TMP}/serial.log"
SOCK = f"{TMP}/mon.sock"
p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
    "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=d1,serial=LONGOSO5",
    "-display", "none", "-serial", f"file:{LOG}",
    "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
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
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        self.drain()

time.sleep(1)
mon = Mon(SOCK)

def serial():
    try:
        return open(LOG, "rb").read().decode(errors="replace")
    except OSError:
        return ""

def wait_for(marker, timeout=40, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial()[since:]:
            return True
        time.sleep(0.3)
    return False

KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus'}
SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7',
           '*': '8', '(': '9', ')': '0', '_': 'minus', '+': 'equal',
           '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash',
           ':': 'semicolon', '"': 'apostrophe', '<': 'comma', '>': 'dot',
           '?': 'slash', '~': 'grave'}
BASE_EXTRA = {'\\': 'backslash', '[': 'bracket_left', ']': 'bracket_right',
              ';': 'semicolon', "'": 'apostrophe', ',': 'comma', '=': 'equal',
              '`': 'grave'}

def key_of(ch):
    if ch in SHIFTED:
        return 'shift-' + SHIFTED[ch]
    if ch in KEYMAP:
        return KEYMAP[ch]
    if ch in BASE_EXTRA:
        return BASE_EXTRA[ch]
    if ch.isupper():
        return 'shift-' + ch.lower()
    return ch

def type_text(text, delay=0.13):
    for ch in text:
        mon.cmd('sendkey ' + key_of(ch) + ' 200', delay)
    mon.cmd('sendkey ret 200', 0.4)

results = []
def check(name, ok):
    results.append((name, bool(ok)))
    print(f"{name}: {bool(ok)}", flush=True)

try:
    check("BOOT_READY", wait_for("READY", 60))
    mark = len(serial())
    type_text("mkbin")
    time.sleep(1.5)
    type_text("ush")
    check("USH_BANNER", wait_for("ush: ring-3 shell", 25, mark))
    time.sleep(1)

    # --- variables, quotes, expansion ---
    type_text("NAME=WORLD")
    time.sleep(0.6)
    type_text("echo HELLO-$NAME > /V1.TXT")
    time.sleep(0.6)
    m = len(serial())
    type_text("cat /V1.TXT")
    check("VAR_EXPAND", wait_for("HELLO-WORLD", 15, m))

    type_text('echo "Q ${NAME} Q" > /V2.TXT')
    time.sleep(0.6)
    m = len(serial())
    type_text("cat /V2.TXT")
    check("DQUOTE_BRACE", wait_for("Q WORLD Q", 15, m))

    type_text("echo 'NO $NAME' > /V3.TXT")
    time.sleep(0.6)
    m = len(serial())
    type_text("cat /V3.TXT")
    check("SQUOTE_LITERAL", wait_for("NO $NAME", 15, m))

    # --- $? reflects the previous command's status ---
    type_text("cd /NOPE")
    time.sleep(0.6)
    m = len(serial())
    type_text("echo STAT-$?")
    check("EXIT_STATUS", wait_for("STAT-1", 15, m))

    # --- glob expansion in echo argv ---
    m = len(serial())
    type_text("echo /V*.TXT")
    seg_ok = False
    t0 = time.time()
    while time.time() - t0 < 15:
        seg = serial()[m:]
        if "V1.TXT" in seg and "V2.TXT" in seg and "V3.TXT" in seg:
            seg_ok = True
            break
        time.sleep(0.3)
    check("GLOB", seg_ok)

    # --- chmod lifecycle ---
    type_text("echo DATA > /RO.TXT")
    time.sleep(0.6)
    type_text("chmod 444 /RO.TXT")
    time.sleep(0.6)
    m = len(serial())
    type_text("ls -l")
    check("LS_L_RO", wait_for("-r--r--r--", 15, m))

    m = len(serial())
    type_text("echo X > /RO.TXT")
    check("WRITE_RO_REFUSED", wait_for("ush: cannot open /RO.TXT", 15, m))

    m = len(serial())
    type_text("rm /RO.TXT")
    check("RM_RO_REFUSED", wait_for("rm: failed", 15, m))

    m = len(serial())
    type_text("cat /RO.TXT")
    check("READ_RO_OK", wait_for("DATA", 15, m))

    type_text("chmod +w /RO.TXT")
    time.sleep(0.6)
    type_text("echo Y > /RO.TXT")
    time.sleep(0.6)
    m = len(serial())
    type_text("cat /RO.TXT")
    yw = False
    t0 = time.time()
    while time.time() - t0 < 15:
        if re.search(r"(?m)^Y\r?$", serial()[m:]):
            yw = True
            break
        time.sleep(0.3)
    check("CHMOD_PLUS_W", yw)

    type_text("rm /RO.TXT")
    time.sleep(0.8)

    # --- getrandom through the rand builtin ---
    m = len(serial())
    type_text("echo RANDCHK")
    time.sleep(0.6)
    type_text("rand")
    rand_ok = False
    t0 = time.time()
    while time.time() - t0 < 15:
        seg = serial()[m:]
        i = seg.find("RANDCHK")
        if i >= 0 and re.search(r"\b[0-9a-f]{16}\b", seg[i:]):
            rand_ok = True
            break
        time.sleep(0.3)
    check("GETRANDOM", rand_ok)

    # --- env shows the variable ---
    m = len(serial())
    type_text("env")
    check("ENV", wait_for("NAME=WORLD", 15, m))

    # --- leave ush, kernel still healthy ---
    type_text("exit")
    time.sleep(2)
    m = len(serial())
    type_text("storagetest")
    check("KERNEL_BACK", wait_for("[NVMe STORAGE TEST] PASS", 40, m))
finally:
    p.terminate()
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()

bad = [n for n, ok in results if not ok]
print("QEMU O5 TEST:", "PASS" if not bad else f"FAIL ({', '.join(bad)})")
print("artifacts:", TMP)
sys.exit(0 if not bad else 1)
