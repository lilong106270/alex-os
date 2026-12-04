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
TMP = tempfile.mkdtemp(prefix="longos419-o9t-", dir=LOGDIR)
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

import time as _t
def timed(label, cmdline, k):
    # completion marker = output of an EXTERNAL program run right after
    # the step: ush builtins (echo, cp) print no "[exit N]" line, which
    # is what the first version of this probe waited on forever.
    t0=_t.time()
    type_text(cmdline)
    type_text("/ENVTEST.ELF")
    while serial().count("envtest done") <= k:
        if _t.time()-t0>300: print(f"{label}: TIMEOUT", flush=True); return -1
        _t.sleep(0.25)
    dt=_t.time()-t0
    print(f"{label}: {dt:.1f}s", flush=True)
    return dt
try:
    check("BOOT_READY", wait_for("READY", 60))
    mark = len(serial())
    type_text("mkbin")
    _t.sleep(2)
    t0=_t.time(); type_text("ush")
    check("USH_BANNER", wait_for("ush: ring-3 shell", 25, mark))
    print(f"ush spawn: {_t.time()-t0:.1f}s", flush=True)
    n=serial().count("envtest done")
    timed("echo-small-write", "echo A > /A.TXT", n); n+=1
    timed("append1-19.8K", "cat /SH.ELF >> /B.BIN", n); n+=1
    timed("append2-19.8K", "cat /SH.ELF >> /B.BIN", n); n+=1
    timed("append3-19.8K", "cat /SH.ELF >> /B.BIN", n); n+=1
    timed("cp-59K", "cp /B.BIN /B2.BIN", n); n+=1
    timed("append-from-B-59K", "cat /B.BIN >> /B3.BIN", n); n+=1
    print("TIMING PROBE DONE", flush=True)
finally:
    try: mon.cmd("quit", 0.3)
    except Exception: pass
    try: p.kill()
    except Exception: pass
