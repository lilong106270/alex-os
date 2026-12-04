#!/usr/bin/env python3
"""LongOS QEMU probe harness (persistent copy).
Usage: probe.py <scenario>
  ring3    - mkhello + run /HELLO.ELF + echo + q + storagetest witness
  battery  - shell command smoke battery + storagetest/storageoptest witnesses
Boots the current build on a fresh NVMe test disk, drives the PS/2
keyboard through the QEMU monitor (one persistent connection), and
asserts on serial-log markers."""
import socket, subprocess, time, os, shutil, sys

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
SCEN = sys.argv[1] if len(sys.argv) > 1 else "ring3"
TMP = f"/tmp/probe-{SCEN}"
shutil.rmtree(TMP, ignore_errors=True)
os.makedirs(TMP)
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"])
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"])
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"
p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
    "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
    "-display", "none", "-serial", f"file:{log}", "-monitor", f"unix:{sockp},server=on,wait=off",
    "-qmp", f"unix:{TMP}/qmp.sock,server=on,wait=off",
    "-no-reboot", "-no-shutdown"], stdout=open(f"{TMP}/qemu.stderr", "wb"), stderr=subprocess.STDOUT)

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.drain()
    def drain(self):
        out = b""
        self.s.settimeout(0.25)
        try:
            while True:
                d = self.s.recv(65536)
                if not d: break
                out += d
        except OSError:
            pass
        return out.decode(errors="replace")
    def cmd(self, c, wait=0.2):
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        return self.drain()

time.sleep(1)
mon = Mon(sockp)

def serial():
    return open(log, "rb").read().decode(errors="replace") if os.path.exists(log) else ""

def wait_for(marker, timeout=40):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial(): return True
        time.sleep(0.3)
    return False

KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus'}
SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7',
           '*': '8', '(': '9', ')': '0', '_': 'minus', '+': 'equal',
           '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash',
           ':': 'semicolon', '"': 'apostrophe', '<': 'comma', '>': 'dot',
           '?': 'slash', '~': 'grave'}
BASE_EXTRA = {'\\': 'backslash', '[': 'bracket_left', ']': 'bracket_right',
              ';': 'semicolon', "'": 'apostrophe', ',': 'comma', '=': 'equal', '`': 'grave'}
def keyname(ch):
    if ch in KEYMAP: return KEYMAP[ch]
    if ch in SHIFTED: return 'shift-' + SHIFTED[ch]
    if ch in BASE_EXTRA: return BASE_EXTRA[ch]
    if ch.isupper(): return 'shift-' + ch.lower()
    return ch

def type_text(text):
    for ch in text:
        mon.cmd(f"sendkey {keyname(ch)}", 0.09)
    mon.cmd("sendkey ret", 0.6)

def click_move(dx, dy):
    mon.cmd(f"mouse_move {dx} {dy}", 0.3)
    time.sleep(0.9)
    mon.cmd("mouse_button 1", 0.3)
    time.sleep(0.6)
    mon.cmd("mouse_button 0", 0.3)
    time.sleep(0.9)

print("READY:", wait_for("[NVMe STORAGE] READY", 60))
time.sleep(2)

if SCEN == "ring3":
    type_text("mkhello")
    time.sleep(1.0)
    print("STATUS_AFTER_MKHELLO:", "running" in mon.cmd("info status"))
    type_text("run /HELLO.ELF")
    print("HELLO_FROM_RING3:", wait_for("Hello from ring 3", 20))
    time.sleep(1)
    for ch in "hi":
        mon.cmd(f"sendkey {ch}", 0.3)
    time.sleep(1.5)
    data = serial()
    i = data.find("Type keys to echo")
    print("ECHO_HI:", i >= 0 and "hi" in data[i:])
    mon.cmd("sendkey q", 0.3)
    print("BYE:", wait_for("bye from ring 3", 10))
    time.sleep(1)
    print("STATUS_AFTER_Q:", "running" in mon.cmd("info status"))
    type_text("storagetest")
    print("SHELL_ALIVE_AFTER_EXIT:", wait_for("[NVMe STORAGE TEST] PASS", 20))

elif SCEN == "shot":
    for c in ["version", "mem", "ps"]:
        type_text(c)
        time.sleep(0.8)
    type_text("mkhello")
    time.sleep(0.8)
    type_text("run /HELLO.ELF")
    ok = wait_for("Hello from ring 3", 20)
    print("RING3_IN_SHOT:", ok)
    time.sleep(1)
    for ch in "hi":
        mon.cmd(f"sendkey {ch}", 0.3)
    time.sleep(1.5)
    mon.cmd(f"screendump {TMP}/shot.ppm", 1.0)
    print("SHOT_SAVED:", os.path.exists(f"{TMP}/shot.ppm"))
    mon.cmd("sendkey q", 0.3)
    time.sleep(1)

elif SCEN == "mouse":
    time.sleep(3)
    mon.cmd(f"screendump {TMP}/a.ppm", 1.0)
    mon.cmd("mouse_move 300 200", 0.3)
    time.sleep(2)
    mon.cmd(f"screendump {TMP}/b.ppm", 1.0)
    mon.cmd("mouse_move 100 100", 0.3)
    time.sleep(2)
    mon.cmd(f"screendump {TMP}/c.ppm", 1.0)
    print("MOUSE_SHOTS:", os.path.exists(f"{TMP}/a.ppm"), os.path.exists(f"{TMP}/b.ppm"), os.path.exists(f"{TMP}/c.ppm"))

elif SCEN == "fault":
    type_text("mkbin")
    time.sleep(1.0)
    type_text("run /BAD.ELF")
    print("FAULT_LOGGED:", wait_for("[FAULT] vec=0000000E", 20))
    print("KILL_MSG:", wait_for("process killed: cpu fault", 10))
    time.sleep(1)
    print("STATUS_AFTER_KILL:", "running" in mon.cmd("info status"))
    type_text("storagetest")
    print("SHELL_ALIVE_AFTER_KILL:", wait_for("[NVMe STORAGE TEST] PASS", 20))

elif SCEN == "spawn":
    type_text("mkbin")
    time.sleep(1.0)
    type_text("spawn /BAD.ELF")
    time.sleep(0.7)
    type_text("spawn /BAD.ELF")
    time.sleep(2)
    data = serial()
    print("BG_FAULTS:", data.count("[FAULT] vec=0000000E"))
    type_text("wait")
    time.sleep(1)
    type_text("storagetest")
    print("SHELL_ALIVE_AFTER_BG:", wait_for("[NVMe STORAGE TEST] PASS", 20))
    mon.cmd(f"screendump {TMP}/end.ppm", 1.0)

elif SCEN == "user":
    type_text("mkbin")
    time.sleep(1.0)
    type_text("write /T2.TXT USERLAND-CAT-OK")
    time.sleep(1.0)
    type_text("run /CAT.ELF /T2.TXT")
    print("USER_CAT_OK:", wait_for("USERLAND-CAT-OK", 25))
    type_text("spawn /SPIN.ELF")
    time.sleep(4)
    data = serial()
    print("SPIN_STEPS:", data.count("spin[pid"), "SPIN_DONE:", "spin done" in data)
    type_text("wait")
    time.sleep(1)
    type_text("storagetest")
    print("SHELL_ALIVE_AFTER_USER:", wait_for("[NVMe STORAGE TEST] PASS", 20))

elif SCEN == "ush":
    type_text("mkbin")
    time.sleep(1.0)
    type_text("write /T2.TXT USERLAND-USH-OK")
    time.sleep(1.0)
    type_text("ush")
    print("USH_BANNER:", wait_for("ush: ring-3 shell", 20))
    time.sleep(1)
    type_text("cat /T2.TXT")
    print("USH_CAT_OK:", wait_for("USERLAND-USH-OK", 25))
    time.sleep(1)
    mon.cmd(f"screendump {TMP}/ush-mid.ppm", 1.0)
    type_text("echo from-user-shell")
    print("USH_ECHO:", wait_for("from-user-shell", 10))
    type_text("exit")
    time.sleep(2)
    mon.cmd(f"screendump {TMP}/ush-end.ppm", 1.0)
    type_text("storagetest")
    print("KERNEL_SHELL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "lsbin":
    type_text("mkbin")
    time.sleep(2)
    type_text("ls")
    time.sleep(1)
    type_text("stat /SH.ELF")
    time.sleep(1)
    type_text("stat /CAT.ELF")
    time.sleep(1)
    mon.cmd(f"screendump {TMP}/ls.ppm", 1.0)

elif SCEN == "term":
    # --- terminal scrollback: fill the tty with 25 lines, scroll up/down ---
    type_text("mkbin")
    time.sleep(1)
    type_text("ush")
    print("TERM_USH:", wait_for("ush: ring-3 shell", 20))
    time.sleep(1)
    type_text("echo first-line > /L.TXT")
    for i in range(2, 26):
        type_text(f"echo line{i} >> /L.TXT")
    type_text("cat /L.TXT")
    time.sleep(2)
    mon.cmd(f"screendump {TMP}/term-bottom.ppm", 1.0)
    click_move(603, 37)          # -> tty scroll-up button (1243,437)
    mon.cmd(f"screendump {TMP}/term-up.ppm", 1.0)
    click_move(0, 262)           # -> tty scroll-down button (1243,699)
    mon.cmd(f"screendump {TMP}/term-down.ppm", 1.0)
    from PIL import Image
    def region(p):
        im = Image.open(p).convert("RGB").crop((30, 425, 1100, 710))
        return im.tobytes()
    a, b, c = region(f"{TMP}/term-bottom.ppm"), region(f"{TMP}/term-up.ppm"), region(f"{TMP}/term-down.ppm")
    print("TERM_SCROLL_DIFFERS:", a != b)
    print("TERM_SCROLL_RESTORES:", a == c)
    type_text("exit")
    time.sleep(2)
    # --- editor: open the file, insert a char at the start, F2 save ---
    type_text("edit /L.TXT")
    print("EDIT_OPEN:", wait_for("[EDIT] open /L.TXT", 20))
    time.sleep(1)
    mon.cmd("sendkey shift-z", 0.4)      # type 'Z' at cursor (offset 0)
    time.sleep(0.5)
    mon.cmd(f"screendump {TMP}/edit-typed.ppm", 1.0)
    mon.cmd("sendkey f2", 0.4)           # save
    print("EDIT_SAVED:", wait_for("[EDIT] saved /L.TXT", 15))
    click_move(-260, -597)       # -> editor close box (983,102)
    time.sleep(1)
    type_text("ush")
    time.sleep(1)
    type_text("cat /L.TXT")
    print("EDIT_ROUNDTRIP:", wait_for("Zfirst-line", 20))
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("TERM_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "store":
    import subprocess as _sp, shutil as _sh
    webdir = "/tmp/longos-web"
    os.makedirs(webdir + "/apps", exist_ok=True)
    open(webdir + "/catalog.txt", "w").write(
        "# LongOS test catalog\n"
        "CLOCK|Clock|A tiny GUI clock from the store|http://10.0.2.2:8123/apps/CLOCK.ELF\n"
        "UPPER|Upper Filter|Turns typed text into uppercase|http://10.0.2.2:8123/apps/UPPER.ELF\n")
    _sh.copy("/home/hatch/workspace/longos-419/fix/longos419/build/CLOCK.ELF", webdir + "/apps/CLOCK.ELF")
    _sh.copy("/home/hatch/workspace/longos-419/fix/longos419/build/UPPER.ELF", webdir + "/apps/UPPER.ELF")
    srv = _sp.Popen(["python3", "-m", "http.server", "8123", "--directory", webdir],
                    stdout=_sp.DEVNULL, stderr=_sp.DEVNULL)
    try:
        # Pointer boots at (640,400). Store window opens at (190,70).
        type_text("store")
        print("STORE_CATALOG:", wait_for("[STORE] catalog apps=00000002", 30))
        mon.cmd(f"screendump {TMP}/store-list.ppm", 1.0)
        click_move(204, -226)      # -> CLOCK row button (844,174): Install
        print("STORE_INSTALL:", wait_for("[STORE] installed CLOCK", 30))
        mon.cmd(f"screendump {TMP}/store-installed.ppm", 1.0)
        click_move(0, 0)           # -> same button, now Run
        print("STORE_RUN:", wait_for("CLOCK-OK", 20))
        time.sleep(2)
        mon.cmd(f"screendump {TMP}/store-clock.ppm", 1.0)
        click_move(-131, 128)      # -> clock window close box (713,302)
        print("STORE_CLOCK_CLOSED:", wait_for("clock: closed", 15))
        type_text("storagetest")
        print("STORE_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))
    finally:
        srv.terminate()

elif SCEN == "browser":
    import subprocess as _sp
    webdir = "/tmp/longos-web"
    os.makedirs(webdir, exist_ok=True)
    open(webdir + "/index.html", "w").write(
        "<html><head><title>Test Home</title></head><body>"
        "<h1>LONGOS WEB TEST</h1><p>Some body text here.</p>"
        "<p><a href=\"page2.html\">Go to page two</a></p><p>tail line</p>"
        "</body></html>")
    open(webdir + "/page2.html", "w").write(
        "<html><head><title>Page Two</title></head><body>"
        "<h1>SECOND PAGE OK</h1><p>You followed a relative link.</p>"
        "<p><a href=\"index.html\">Back home</a></p>"
        "</body></html>")
    srv = _sp.Popen(["python3", "-m", "http.server", "8123", "--directory", webdir],
                    stdout=_sp.DEVNULL, stderr=_sp.DEVNULL)
    try:
        # Pointer boots at (640,400). Browser window opens at (110,46).
        type_text("browser")
        print("BROWSE_OPEN:", wait_for("[BROWSE] open about:start", 20))
        mon.cmd(f"screendump {TMP}/browse-start.ppm", 1.0)
        click_move(-502, -160)     # -> "Local test server home" link (138,240); O41-2: h1 renders scale-2 (32px), link line sits 16px lower than the 16px-line era
        print("BROWSE_NAV1:", wait_for("[BROWSE] open http://10.0.2.2:8123/index.html", 30))
        print("BROWSE_LOAD1:", wait_for("[BROWSE] loaded", 20))
        mon.cmd(f"screendump {TMP}/browse-index.ppm", 1.0)
        click_move(12, -48)        # -> "Go to page two" link (150,192), display line 4 of index.html (h1 scale-2 shift included)
        print("BROWSE_NAV2:", wait_for("[BROWSE] open http://10.0.2.2:8123/page2.html", 30))
        mon.cmd(f"screendump {TMP}/browse-page2.ppm", 1.0)
        click_move(-19, -107)      # -> back button (131,85)
        ok = False
        t0 = time.time()
        while time.time() - t0 < 30:
            if serial().count("[BROWSE] open http://10.0.2.2:8123/index.html") >= 2: ok = True; break
            time.sleep(0.5)
        print("BROWSE_BACK:", ok)
        click_move(379, 0)         # -> address bar (510,85)
        time.sleep(0.5)
        type_text("http://10.0.2.2:8123/page2.html")
        ok = False
        t0 = time.time()
        while time.time() - t0 < 30:
            if serial().count("[BROWSE] open http://10.0.2.2:8123/page2.html") >= 2: ok = True; break
            time.sleep(0.5)
        print("BROWSE_URLBAR:", ok)
        mon.cmd(f"screendump {TMP}/browse-final.ppm", 1.0)
    finally:
        srv.terminate()

elif SCEN == "fetch":
    import subprocess as _sp
    webdir = "/tmp/longos-web"
    os.makedirs(webdir, exist_ok=True)
    open(webdir + "/hello.txt", "w").write("HELLO-FROM-HOST-SERVER\nsecond line\n")
    srv = _sp.Popen(["python3", "-m", "http.server", "8123", "--directory", webdir],
                    stdout=_sp.DEVNULL, stderr=_sp.DEVNULL)
    try:
        type_text("mkbin")
        time.sleep(1)
        type_text("ush")
        print("FETCH_USH:", wait_for("ush: ring-3 shell", 20))
        time.sleep(1)
        type_text("fetch http://10.0.2.2:8123/hello.txt /HELLO.TXT")
        print("FETCH_LOCAL:", wait_for("bytes saved to /HELLO.TXT", 40))
        type_text("cat /HELLO.TXT")
        print("FETCH_CONTENT:", wait_for("HELLO-FROM-HOST-SERVER", 15))
        # NOTE: no DNS-name fetch is asserted here - this sandbox blocks
        # UDP outright and resets TCP/53 (verified from the host itself),
        # so guest-side name resolution has no working transport in this
        # environment. The UDP DNS resolver is implemented and used
        # whenever a URL has a hostname; probes use IP literals.
        type_text("exit")
        time.sleep(2)
        type_text("storagetest")
        print("FETCH_STORAGE:", wait_for("[NVMe STORAGE TEST] PASS", 25))
    finally:
        srv.terminate()

elif SCEN == "net":
    print("NET_DRIVER:", wait_for("[NET] rtl8139", 30))
    type_text("net")
    time.sleep(1)
    type_text("ping 10.0.2.2")
    print("NET_ARP_GW:", wait_for("[NET] arp 10.0.2.2 ->", 30))
    # Slirp answers ICMP echo for the gateway itself (rtt ~2 ticks).
    # External ICMP (1.1.1.1) still cannot reply: the sandbox host has
    # raw ICMP disabled entirely, so slirp has nothing to forward to.
    # What is asserted for the external target: correct gateway-hop ARP.
    print("NET_PING_GW:", wait_for("[NET] ping ok", 30))
    type_text("ping 1.1.1.1")
    ok = False
    t0 = time.time()
    while time.time() - t0 < 40:
        if serial().count("[NET] arp 10.0.2.2 ->") >= 2: ok = True; break
        time.sleep(0.5)
    print("NET_ARP_HOP_EXT:", ok)
    type_text("storagetest")
    print("NET_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "keytest":
    type_text("ush")
    print("BANNER:", wait_for("ush: ring-3 shell", 25))
    time.sleep(1)
    type_text("echo A>B|C&D<E?F")
    time.sleep(1.5)
    s = serial()
    i = s.rfind("echo")
    print("ECHO_LINE:", repr(s[i:i + 40]))

elif SCEN == "linux":
    import re
    def wait_tail(mark, pat, timeout=20):
        end = time.time() + timeout
        while time.time() < end:
            if pat in serial()[mark:]:
                return True
            time.sleep(0.4)
        return pat in serial()[mark:]
    type_text("mkbin")
    time.sleep(1)
    type_text("write /T2.TXT userland-ush-ok")
    time.sleep(0.5)
    type_text("write /USHRC.TXT echo rc-boot-ok")
    time.sleep(0.5)
    type_text("date")
    time.sleep(1.2)
    mon.cmd("screendump /tmp/probe-linux/kdate.ppm", 1.0)
    print("KERN_DATE: screenshot saved (kernel shell output is framebuffer-only)")
    mark = len(serial())
    type_text("ush")
    print("USH_BANNER:", wait_tail(mark, "ush: ring-3 shell", 25))
    print("USHRC_RAN:", wait_tail(mark, "rc-boot-ok", 15))
    def check(cmd, pat):
        m = len(serial())
        type_text(cmd)
        return wait_tail(m, pat, 20)
    print("USH_PWD_ROOT:", check("pwd", "/\n"))
    type_text("mkdir /D2")
    time.sleep(0.8)
    type_text("cd /D2")
    time.sleep(0.8)
    print("USH_PWD_D2:", check("pwd", "/D2\n"))
    type_text("touch F.TXT")
    time.sleep(0.8)
    print("USH_LS_D2:", check("ls", "F.TXT"))
    type_text("cd /")
    time.sleep(0.8)
    type_text("cp /T2.TXT /R1.TXT")
    time.sleep(0.8)
    print("USH_CP_CAT:", check("cat /R1.TXT", "userland-ush-ok"))
    type_text("echo hello-redir > /R2.TXT")
    time.sleep(0.8)
    print("USH_REDIR:", check("cat /R2.TXT", "hello-redir"))
    type_text("echo second-line >> /R2.TXT")
    time.sleep(0.8)
    print("USH_APPEND:", check("cat /R2.TXT", "second-line"))
    print("USH_PIPE:", check("cat /T2.TXT | upper", "USERLAND-USH-OK"))
    print("USH_REDIR_IN:", check("upper < /R2.TXT", "HELLO-REDIR"))
    print("USH_UNAME:", check("uname", "LongOS 6.8 x86_64"))
    print("USH_DATE:", check("date", "2026-"))
    print("USH_FREE:", check("free", "mem free"))
    print("USH_PS:", check("ps", "idle"))
    mark = len(serial())
    type_text("spin 200 &")
    time.sleep(2)
    mtid = re.search(r"spin\[pid (\d+)\]", serial()[mark:])   # ush's own "[tid N]" line can interleave with the child's output; spin's per-step lines carry the pid intact
    tid = mtid.group(1) if mtid else "?"
    print("USH_SPIN_TID:", tid)
    type_text(f"kill {tid}")
    time.sleep(1)
    print("USH_KILL_WAIT:", check("wait", f"[bg {tid} exit 137]"))
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("LINUX_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "guiapp":
    type_text("mkbin")
    time.sleep(1)
    type_text("ush")
    print("USH_BANNER:", wait_for("ush: ring-3 shell", 25))
    time.sleep(1)
    type_text("gui")
    print("GUIAPP_OPEN:", wait_for("GUIAPP-OK", 25))
    time.sleep(1.5)
    mon.cmd("screendump /tmp/probe-guiapp/guiapp.ppm", 1.0)
    click_move(-240, -100)          # pointer (640,400) -> (400,300), inside the ring-3 window
    print("GUIAPP_CLICK1:", wait_for("window closed, clicks 1", 40))
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("GUIAPP_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "bigwrite":
    type_text("mkbin")
    time.sleep(1)
    type_text("run /BIG.ELF")
    print("BIGWRITE:", wait_for("BIGWRITE-OK 6000", 30))
    type_text("storagetest")
    print("STORAGE_AFTER:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "gui":
    # Pointer boots at (640,400). All moves below are relative deltas.
    type_text("mkbin")
    time.sleep(1.0)
    # O18: icons open on double-click - two quick presses (~1.1 s
    # apart, inside the WM's 1.5 s window) after a single move.
    def icon_dblclick(dx, dy):
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        time.sleep(2.5)
        mon.cmd("mouse_button 1", 0.2); time.sleep(0.15); mon.cmd("mouse_button 0", 0.2)
        time.sleep(0.15)
        mon.cmd("mouse_button 1", 0.2); time.sleep(0.15); mon.cmd("mouse_button 0", 0.2)
        time.sleep(0.6)
    icon_dblclick(580, -160)       # -> Files icon (1220,240)
    icon_dblclick(0, 0)            # again: the first press can be swallowed
                                   # by the poll cycle; a later pair lands
    print("WM_OPEN_FILES:", wait_for("[WM] open files", 15))
    mon.cmd(f"screendump {TMP}/gui-files.ppm", 1.0)
    # drag the Files window by its title bar: grab (600,122), move +60,+40
    mon.cmd("mouse_move -620 -118", 0.3)
    time.sleep(0.9)
    mon.cmd("mouse_button 1", 0.3)
    time.sleep(0.6)
    mon.cmd("mouse_move 60 40", 0.3)
    time.sleep(0.9)
    mon.cmd("mouse_button 0", 0.3)
    time.sleep(0.9)
    print("WM_DRAG_FILES:", wait_for("[WM] drag files", 15))
    click_move(-178, 623)          # -> System taskbar button (482,785)
    print("WM_OPEN_SYSTEM:", wait_for("[WM] open system", 15))
    mon.cmd(f"screendump {TMP}/gui-win.ppm", 1.0)
    click_move(481, -603)          # -> System close box (963,182)
    print("WM_CLOSE_SYSTEM:", wait_for("[WM] close system", 15))
    click_move(-585, 603)          # -> Files taskbar button (378,785)
    print("WM_FOCUS_FILES:", wait_for("[WM] focus files", 15))
    click_move(0, 0)               # active window's taskbar button minimizes
    print("WM_MIN_FILES:", wait_for("[WM] minimize files", 15))
    click_move(0, 0)               # and clicking again restores it
    print("WM_RESTORE_FILES:", wait_for("[WM] open files", 15))
    icon_dblclick(842, -625)       # -> User Shell icon (1220,160)
    icon_dblclick(0, 0)            # (same first-press insurance)
    print("WM_USH_BANNER:", wait_for("ush: ring-3 shell", 25))
    time.sleep(1)
    type_text("echo guiwm-ok")
    print("WM_USH_ECHO:", wait_for("guiwm-ok", 15))
    type_text("exit")
    time.sleep(2)
    mon.cmd(f"screendump {TMP}/gui-final.ppm", 1.0)
    type_text("storagetest")
    print("WM_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "battery":
    BATTERY = ["help", "version", "time", "mem", "ps", "ls",
     "write /T1.TXT hello", "cat /T1.TXT", "stat /T1.TXT",
     "touch /T2.TXT", "mv /T2.TXT /T3.TXT", "rm /T3.TXT",
     "mkdir /D1", "cd /D1", "pwd", "cd /", "echo hello", "sync",
     "open /T1.TXT", "read", "close", "clear"]
    for c in BATTERY:
        type_text(c)
        time.sleep(0.7)
    print("STATUS_AFTER_BATTERY:", "running" in mon.cmd("info status"))
    type_text("storagetest")
    print("WITNESS_STORAGE:", wait_for("[NVMe STORAGE TEST] PASS", 20))
    type_text("storageoptest")
    print("WITNESS_OPS:", wait_for("[NVMe DIRECTORY TEST] PASS", 20))

elif SCEN == "mix":
    # N1: background spin (line assembled from ~8 tiny writes) must never
    # shred into foreground output character-wise any more.
    import re
    type_text("mkbin")
    time.sleep(1)
    type_text("ush")
    print("MIX_USH:", wait_for("ush: ring-3 shell", 20))
    time.sleep(1)
    type_text("spin 24 &")
    time.sleep(3)
    for i in range(4):
        type_text(f"echo fg-line-{i}")
        time.sleep(1.2)
    type_text("wait")            # drain the background spinner fully
    time.sleep(2)
    data = serial()
    full = re.findall(r"spin\[pid \d+\] step \d+ t=\d+", data)
    frag = [ln for ln in data.split("\n") if "spin" in ln and "step" in ln]
    bad = [ln for ln in frag if not re.search(r"spin\[pid \d+\] step \d+ t=\d+\s*$", ln)]
    print("MIX_SPIN_LINES:", len(full), "MIX_CORRUPT:", len(bad))
    print("MIX_BG_DONE:", "[bg" in data and "exit 7]" in data)
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("MIX_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "chunk":
    # N2: a raw-socket server answers Transfer-Encoding: chunked with
    # awkward split points; the guest must reassemble the plain body.
    import socket as _sk, threading as _th, re
    body_text = "".join(f"CHUNK-LINE-{i:02d} the quick brown fox jumps over the lazy dog\n" for i in range(6))
    raw = body_text.encode()
    def serve():
        srv = _sk.socket(); srv.setsockopt(_sk.SOL_SOCKET, _sk.SO_REUSEADDR, 1)
        srv.bind(("127.0.0.1", 8124)); srv.listen(1); srv.settimeout(90)
        try:
            conn, _ = srv.accept(); conn.settimeout(15)
            req = b""
            while b"\r\n\r\n" not in req:
                d = conn.recv(4096)
                if not d: break
                req += d
            parts = [raw[:7], raw[7:100], raw[100:101], raw[101:]]
            out = b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
            for pt in parts:
                if pt: out += ("%x\r\n" % len(pt)).encode() + pt + b"\r\n"
            out += b"0\r\nX-Trailer: done\r\n\r\n"
            conn.sendall(out); conn.close()
        except Exception as e:
            print("CHUNK_SERVER_ERR:", e)
        finally:
            srv.close()
    _th.Thread(target=serve, daemon=True).start()
    type_text("mkbin")
    time.sleep(1)
    type_text("ush")
    print("CHUNK_USH:", wait_for("ush: ring-3 shell", 20))
    time.sleep(1)
    type_text("fetch http://10.0.2.2:8124/chunk.txt /CHUNK.TXT")
    print("CHUNK_SAVED:", wait_for("bytes saved to /CHUNK.TXT", 40))
    type_text("cat /CHUNK.TXT")
    print("CHUNK_FIRST:", wait_for("CHUNK-LINE-00", 15))
    print("CHUNK_LAST:", wait_for("CHUNK-LINE-05", 15))
    data = serial().replace("\r\n", "\n")
    print("CHUNK_JOINED:", "the lazy dog\nCHUNK-LINE-01" in data)
    print("CHUNK_NO_SIZE_LINES:", not re.search(r"\n[0-9a-f]{1,4}\nCHUNK-LINE", data))
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("CHUNK_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "wheel":
    # N3: wheel events injected over QMP input-send-event (HMP has no
    # wheel). QEMU turns wheel button events into IntelliMouse packets
    # only if the guest did the sample-rate knock - exactly what we test.
    import subprocess as _sp, json as _json
    webdir = "/tmp/longos-web"
    os.makedirs(webdir, exist_ok=True)
    lines = "".join(f"<p>WHEEL-LINE-{i:02d} scroll me</p>" for i in range(60))
    open(webdir + "/tall.html", "w").write(
        "<html><head><title>Tall</title></head><body><h1>TALL PAGE</h1>" + lines + "</body></html>")
    srv = _sp.Popen(["python3", "-m", "http.server", "8123", "--directory", webdir],
                    stdout=_sp.DEVNULL, stderr=_sp.DEVNULL)
    qmp = None
    try:
        type_text("browser")
        print("WHEEL_OPEN:", wait_for("[BROWSE] open about:start", 20))
        click_move(-130, -315)     # -> address bar (510,85)
        time.sleep(0.5)
        type_text("http://10.0.2.2:8123/tall.html")
        print("WHEEL_NAV:", wait_for("[BROWSE] open http://10.0.2.2:8123/tall.html", 30))
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/wheel-a.ppm", 1.0)
        # QMP side channel for wheel injection
        qs = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        qs.connect(f"{TMP}/qmp.sock"); qs.settimeout(5)
        f = qs.makefile("rw")
        f.readline()
        f.write(_json.dumps({"execute": "qmp_capabilities"}) + "\n"); f.flush(); f.readline()
        def wheel(btn):
            ev = {"execute": "input-send-event", "arguments": {"events": [
                {"type": "btn", "data": {"button": btn, "down": True}},
                {"type": "btn", "data": {"button": btn, "down": False}}]}}
            f.write(_json.dumps(ev) + "\n"); f.flush()
            print("QMP_RESP:", f.readline().strip()[:200])
        mon.cmd("mouse_move -10 215", 0.3)   # pointer was left at (510,85) by the address-bar click -> (500,300), over the browser window
        time.sleep(1)
        for _ in range(3):
            wheel("wheel-down"); time.sleep(0.7)
        print("WHEEL_SERIAL:", wait_for("[WM] wheel browser", 15))
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/wheel-b.ppm", 1.0)
        from PIL import Image
        def region(p):
            im = Image.open(p).convert("RGB").crop((130, 140, 900, 500))
            return im.tobytes()
        print("WHEEL_SCROLLED:", region(f"{TMP}/wheel-a.ppm") != region(f"{TMP}/wheel-b.ppm"))
        mon.cmd("mouse_move 100 250", 0.3)      # -> (600,550), over the tty panel
        time.sleep(1)
        wheel("wheel-up"); time.sleep(0.7)
        print("WHEEL_TTY:", wait_for("[WM] wheel tty", 15))
        qs.close()
    finally:
        srv.terminate()

elif SCEN == "edit2":
    # N4: Ctrl+Z undoes a coalesced typing run; Ctrl+F find jumps the
    # cursor so the next typed char lands at the match.
    type_text("mkbin")
    time.sleep(1)
    type_text("write /E.TXT alpha beta gamma")
    time.sleep(1)
    type_text("edit /E.TXT")
    print("EDIT2_OPEN:", wait_for("[EDIT] open /E.TXT", 20))
    time.sleep(1)
    for ch in "xyz":
        mon.cmd(f"sendkey {ch}", 0.3)
    time.sleep(0.5)
    mon.cmd("sendkey ctrl-z", 0.5)
    time.sleep(0.5)
    mon.cmd("sendkey f2", 0.4)
    print("EDIT2_UNDONE_SAVE:", wait_for("[EDIT] saved /E.TXT bytes=00000010", 15))
    mon.cmd("sendkey ctrl-f", 0.5)
    time.sleep(0.5)
    for ch in "beta":
        mon.cmd(f"sendkey {ch}", 0.25)
    mon.cmd("sendkey ret", 0.5)
    time.sleep(0.5)
    mon.cmd("sendkey shift-x", 0.4)   # insert X at the match (offset 6)
    time.sleep(0.5)
    mon.cmd("sendkey f2", 0.4)
    print("EDIT2_FIND_SAVE:", wait_for("[EDIT] saved /E.TXT bytes=00000011", 15))
    click_move(343, -298)             # -> editor close box (983,102)
    time.sleep(1)
    type_text("ush")
    time.sleep(1)
    type_text("cat /E.TXT")
    print("EDIT2_CONTENT:", wait_for("alpha Xbeta gamma", 20))
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("EDIT2_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

elif SCEN == "mix2":
    # N1 bisect: two background spins + foreground cat bursts, no typing
    # while they run - isolates proc-vs-proc locking from echo timing.
    import re
    type_text("mkbin")
    time.sleep(1)
    type_text("write /M.TXT MARKER-CAT-LINE")
    time.sleep(1)
    type_text("ush")
    print("MIX2_USH:", wait_for("ush: ring-3 shell", 20))
    time.sleep(1)
    type_text("spin 30 &")
    time.sleep(0.3)
    type_text("spin 30 &")
    time.sleep(2)
    for i in range(3):
        type_text("cat /M.TXT")
        time.sleep(1.5)
    type_text("wait")
    time.sleep(3)
    type_text("wait")
    time.sleep(2)
    data = serial()
    frag = [ln for ln in data.split("\n") if "spin" in ln and "step" in ln]
    bad = [ln for ln in frag if not re.search(r"spin\[pid \d+\] step \d+ t=\d+\s*$", ln)]
    print("MIX2_SPIN_LINES:", len(frag), "MIX2_CORRUPT:", len(bad))
    for b in bad[:4]: print("MIX2_BAD:", repr(b))
    print("MIX2_CAT_OK:", data.count("MARKER-CAT-LINE") >= 3)
    type_text("exit")
    time.sleep(2)
    type_text("storagetest")
    print("MIX2_KERNEL_BACK:", wait_for("[NVMe STORAGE TEST] PASS", 25))

mon.cmd("quit", 0.3)
try: p.wait(timeout=8)
except Exception: p.kill()
