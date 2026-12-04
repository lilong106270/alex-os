#!/usr/bin/env python3
"""LongOS O9 acceptance: ranged I/O - big-file appends/copies are fast.

ush variables now reach spawned programs: spawn3 (syscall 34) carries
an env block, the kernel lays out envp on the child stack (rdx entry
register), and ush imports its own envp at startup so nested shells
inherit too. Verified end to end on the serial log: direct envtest
output, the unset negative case, and a nested ush whose USHRC echoes
an inherited variable.
"""
import os, re, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LOGDIR = os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp")
TMP = tempfile.mkdtemp(prefix="longos419-o9-", dir=LOGDIR)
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
    "-device", "nvme,drive=d1,serial=LONGOSO9",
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
    time.sleep(2)
    type_text("ush")
    check("USH_BANNER", wait_for("ush: ring-3 shell", 25, mark))

    # --- nested ush: /SH.ELF (19,800 bytes) could not even be written
    # before O8 (16,384 staging cap). The child imports envp and its
    # USHRC echoes the inherited BAR back. ---
    m = len(serial())
    type_text("BAR=world42")
    type_text("echo 'echo RCVAL=$BAR' > /USHRC.TXT")
    time.sleep(1)
    type_text("/SH.ELF")
    check("NESTED_BANNER", wait_for("ush: ring-3 shell", 25, m))
    check("NESTED_IMPORT", wait_for("RCVAL=world42", 25, m))
    type_text("exit")
    time.sleep(1.5)
    # parent still alive and still has its variables
    m = len(serial())
    type_text("/ENVTEST.ELF")
    check("PARENT_ALIVE", wait_for("ENV BAR=world42", 15, m))

    # --- a copied shell binary executes (byte-complete 19.8 KB copy) ---
    m = len(serial())
    type_text("cp /SH.ELF /SH2.ELF")
    time.sleep(2)
    type_text("/SH2.ELF")
    check("COPY_RUNS", wait_for("ush: ring-3 shell", 25, m))
    type_text("exit")
    time.sleep(1.5)

    # --- ~99 KB file via appends, then a full vfs copy of it ---
    # Timing methodology: the harness types at ~0.65 s per key
    # (200 ms sendkey hold + monitor round-trip), so host wall time
    # measures the KEYBOARD, not the guest (a 2-byte write and a
    # 59 KB copy both "took" ~20 s in an early probe). Guest time is
    # therefore measured from the moment typing finishes (the guest
    # cannot start before Enter) to the completion marker.
    m = len(serial())
    appends_ok = True
    app_dt = None
    for i in range(5):
        type_text("cat /SH.ELF >> /BIG.BIN")
        t0 = time.time()
        while serial()[m:].count("[exit 0]") < i + 1:
            if time.time() - t0 > 120:
                appends_ok = False
                break
            time.sleep(0.5)
        if i == 0:
            app_dt = time.time() - t0
        if not appends_ok:
            break
    check("BIG_APPENDS", appends_ok)
    print(f"guest time, one 19.8 KB append: {app_dt:.1f}s", flush=True)
    check("APPEND_FAST", app_dt is not None and app_dt < 60)
    type_text("cp /BIG.BIN /BIG2.BIN")
    # cp is an ush builtin (no [exit] line): its completion marker is
    # the fresh "ush> " prompt printed when it returns.
    t0 = time.time()
    m_cp = len(serial())
    while "ush> " not in serial()[m_cp:]:
        if time.time() - t0 > 180:
            break
        time.sleep(0.5)
    cp_dt = time.time() - t0
    print(f"guest time, cp of ~99 KB: {cp_dt:.1f}s", flush=True)
    check("BIG_CP_FAST", cp_dt < 60)
    type_text("echo CPSTAT=$?")
    check("BIG_CP_OK", wait_for("CPSTAT=0", 30, m))

    # --- leave ush, kernel still healthy ---
    type_text("exit")
    time.sleep(1.5)
    m = len(serial())
    type_text("storagetest")
    check("KERNEL_BACK", wait_for("[NVMe STORAGE TEST] PASS", 30, m))
finally:
    try:
        mon.cmd("quit", 0.3)
    except Exception:
        pass
    try:
        p.kill()
    except Exception:
        pass

failed = [n for n, ok in results if not ok]
print(f"artifacts: {TMP}")
if failed:
    print("QEMU O9 TEST: FAIL " + ",".join(failed))
    sys.exit(1)
print(f"QEMU O9 TEST: PASS ({len(results)}/{len(results)} checks)")
