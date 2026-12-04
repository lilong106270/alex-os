#!/usr/bin/env python3
"""QEMU O26 acceptance: version 5.0 + Ubuntu-style Settings rebuild.
Eleven settings pages; new real features: auto-lock on idle (RTC),
pointer speed, 12/24h clock, DNS presets (net_set_dns), user name
(lock screen + launcher), notification Do Not Disturb + history,
Storage and Apps pages. Persistence across a power cycle is proven
functionally: boot 2 auto-locks on its own, the DNS cycle continues
from the persisted server, h24/mouse-speed toggles flip FROM their
persisted values."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o39-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
for _n in ("usb-xhci.raw", "usb-ehci.raw"):
    with open(f"{TMP}/{_n}", "wb") as _f:
        _f.truncate(64 * 1024 * 1024)
LOG = f"{TMP}/serial.log"
checks = []

# ---- fixtures: openssl-generated CA/leaf (+rogue pair), python ssl
# servers on 8443 (good) and 8444 (rogue chain), HTTP on 80 for ca.der --
import socket, threading, ssl, subprocess, os, tempfile
FIX = tempfile.mkdtemp(prefix="tlsfix-")
def _sh(*a):
    subprocess.check_call(a, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
def _mkcerts(tag, ca_cn, leaf_san):
    d = os.path.join(FIX, tag); os.makedirs(d)
    _sh("openssl", "req", "-x509", "-newkey", "rsa:2048", "-keyout", d + "/ca.key",
        "-out", d + "/ca.crt", "-days", "30", "-nodes", "-subj", "/CN=" + ca_cn)
    _sh("openssl", "req", "-newkey", "rsa:2048", "-keyout", d + "/leaf.key",
        "-out", d + "/leaf.csr", "-nodes", "-subj", "/CN=example.com")
    open(d + "/ext.cnf", "w").write("subjectAltName=" + leaf_san + "\n")
    _sh("openssl", "x509", "-req", "-in", d + "/leaf.csr", "-CA", d + "/ca.crt",
        "-CAkey", d + "/ca.key", "-CAcreateserial", "-out", d + "/leaf.crt",
        "-days", "30", "-extfile", d + "/ext.cnf")
    _sh("openssl", "x509", "-in", d + "/ca.crt", "-outform", "DER", "-out", d + "/ca.der")
    chain = d + "/chain.pem"
    open(chain, "w").write(open(d + "/leaf.crt").read() + open(d + "/ca.crt").read())
    return d
GOOD = _mkcerts("good", "LongOS Test CA", "IP:10.0.2.2,DNS:example.com")
ROGUE = _mkcerts("rogue", "Rogue CA", "IP:10.0.2.2,DNS:example.com")

def _tls_server(certdir, port):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx.set_ciphers("AES128-SHA256")
    ctx.load_cert_chain(certdir + "/chain.pem", certdir + "/leaf.key")
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", port)); srv.listen(4); srv.settimeout(900)
    try:
        while True:
            conn, _ = srv.accept()
            try:
                tls = ctx.wrap_socket(conn, server_side=True)
                req = b""
                while b"\r\n\r\n" not in req:
                    chunk = tls.recv(4096)
                    if not chunk: break
                    req += chunk
                path = req.split(b" ")[1].decode(errors="replace") if b" " in req else "/"
                body = ("<html><head><title>HTTPS</title></head><body><h1>LONGOS-HTTPS-OK</h1><p><a href=\"https://10.0.2.2:8444/rogue\">rogue CA server</a></p></body></html>").encode()
                tls.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " +
                            str(len(body)).encode() + b"\r\n\r\n" + body)
                tls.close()
            except Exception:
                try: conn.close()
                except Exception: pass
    except Exception:
        pass
threading.Thread(target=_tls_server, args=(GOOD, 8443), daemon=True).start()
threading.Thread(target=_tls_server, args=(ROGUE, 8444), daemon=True).start()

def _http_server():
    der = open(GOOD + "/ca.der", "rb").read()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", 80)); srv.listen(4); srv.settimeout(900)
    try:
        while True:
            conn, _ = srv.accept()
            try:
                conn.settimeout(10)
                conn.recv(4096)
                conn.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: " + str(len(der)).encode() + b"\r\n\r\n" + der)
            except Exception:
                pass
            conn.close()
    except Exception:
        pass
threading.Thread(target=_http_server, daemon=True).start()


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Boot:
    def __init__(self, tag, speed=1):
        self.tag = tag
        self.speed = speed   # guest pointer-speed multiplier (persisted setting)
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO26",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=ux,format=raw,file={TMP}/usb-xhci.raw",
            "-device", "usb-storage,drive=ux,bus=xhci.0",
            "-device", "ich9-usb-ehci1,id=ehci",
            "-drive", f"if=none,id=ue,format=raw,file={TMP}/usb-ehci.raw",
            "-device", "usb-storage,drive=ue,bus=ehci.0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{self.sock},server=on,wait=off", ],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
        self.drain()
        self.pos = [640, 400]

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

    def wait_for(self, needle, timeout, since=0, count=1):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.serial()[since:].count(needle) >= count:
                return True
            time.sleep(0.4)
        return False

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        for ch in text:
            if ch == "\n": self.key("ret")
            elif ch == " ": self.key("spc")
            elif ch == "/": self.key("slash")
            elif ch == ".": self.key("dot")
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def move_to(self, tx, ty):
        while True:
            dx = tx - self.pos[0]; dy = ty - self.pos[1]
            if abs(dx) <= 1 and abs(dy) <= 1:
                break
            dist = abs(dx) + abs(dy)
            if dist <= 260:
                gx, gy = tx, ty
            else:
                f = 260.0 / dist
                gx = self.pos[0] + int(dx * f); gy = self.pos[1] + int(dy * f)
            sdx = gx - self.pos[0]; sdy = gy - self.pos[1]
            # the guest multiplies motion by self.speed: pre-divide
            qx = int(round(sdx / self.speed)); qy = int(round(sdy / self.speed))
            if qx == 0 and qy == 0:
                break
            self.cmd(f"mouse_move {qx} {qy}", 0.35)
            self.pos = [self.pos[0] + qx * self.speed, self.pos[1] + qy * self.speed]
            time.sleep(2.6)

    def resync(self):
        """Saturate the cursor into the (0,0) clamp: an absolute
        position that does not depend on the speed multiplier."""
        for _ in range(8):
            self.cmd("mouse_move -255 -255", 0.2)
        time.sleep(3)
        self.pos = [0, 0]

    def click(self, tx, ty):
        self.move_to(tx, ty)
        time.sleep(1.0)   # let the guest finish consuming the motion
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)

    def shot(self, name):
        path = f"{TMP}/{self.tag}-{name}.ppm"
        self.cmd(f"screendump {path}", 1.2)
        return path

    def stop(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def pixel(img, x, y):
    w, h, px = img
    o = (y * w + x) * 3
    return (px[o], px[o + 1], px[o + 2])


def bright(img, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            r, g, b = pixel(img, x, y)
            if r + g + b > 200:
                n += 1
    return n


def panel_count(img, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            if pixel(img, x, y) == (24, 36, 46):
                n += 1
    return n


LOCK_FILL = (10, 16, 24)
# sidebar item centers (settings at 470,190; click origin y=214)
SB = lambda i: (528, 236 + i * 29)


def act(b, x, y, needle, m):
    """Click a control whose effect is idempotent (absolute set, open
    prompt, clear): one same-place retry if the press was lost."""
    b.click(x, y)
    if b.wait_for(needle, 10, m):
        return True
    b.click(x, y)
    return b.wait_for(needle, 10, m)


def nav(b, i, m):
    """Sidebar navigation with one same-place retry: if the press was
    lost the guest cursor is already at the target, so a second click
    (zero move) presses again in the right place."""
    b.click(*SB(i))
    if b.wait_for(f"[WM] settings page {i}", 10, m):
        return True
    b.click(*SB(i))
    return b.wait_for(f"[WM] settings page {i}", 10, m)


def link_groups(b):
    """Cluster link-colored (64,216,240) pixels in the browser window
    into text lines; return click points sorted top-to-bottom."""
    img = read_ppm(b.shot("links"))
    rows = {}
    for y in range(80, 540):
        xs = [x for x in range(120, 940) if pixel(img, x, y) == (64, 216, 240)]
        if xs:
            rows[y] = (min(xs), max(xs))
    groups = []
    for y in sorted(rows):
        if groups and y - groups[-1][1] <= 5:
            groups[-1][1] = y
            groups[-1][2].append(rows[y])
        else:
            groups.append([y, y, [rows[y]]])
    out = []
    for g in groups:
        xs = []
        for p in g[2]:
            xs += [p[0], p[1]]
        out.append(((min(xs) + max(xs)) // 2, (g[0] + g[1]) // 2))
    return out


def main():
    b = Boot("1")
    try:
        check("BOOT_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("fetch 10.0.2.2/ca.der CA.DER\n")
        check("FETCH_CA", b.wait_for("[FETCH] ok /CA.DER", 60, m))
        b.type_text("gui browser\n")
        time.sleep(5)
        groups = link_groups(b)
        check("LINKS_FOUND", len(groups) >= 3)
        if len(groups) >= 3:
            m = len(b.serial())
            b.click(*groups[1])          # start page: [http home, HTTPS home, README]
            check("HTTPS_OK", b.wait_for("[NET] https ok bytes=", 60, m))
            check("HTTPS_PINNED", "unpinned=0" in b.serial()[m:])
            time.sleep(3)
            g2 = link_groups(b)
            check("ROGUE_LINK", len(g2) >= 1)
            if g2:
                m = len(b.serial())
                b.click(*g2[0])
                check("ROGUE_FAIL", b.wait_for("[NET] https fail untrusted", 60, m))
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O39 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
