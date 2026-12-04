#!/usr/bin/env python3
"""QEMU O36-7 acceptance, part 2: IPP + PWG Raster backend.
A Python IPP fixture server (port 8631) accepts the guest's Print-Job,
parses the IPP envelope, then parses the PWG stream with an independent
implementation of PWG 5102.4 PackBits unpacking and checks the header
fields and the unpacked bitmap against a host-side reference raster
computed from src/font.h. The fixture answers IPP successful-ok.
Guest command: printipp 10.0.2.2:8631 /ipp/print
"""
import socket, subprocess, time, os, shutil, re, threading

ROOT = "/home/hatch/workspace/longos-419/fix/longos419"
TMP = "/tmp/longos419-o36h-run"
shutil.rmtree(TMP, ignore_errors=True)
os.makedirs(TMP)
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"

checks = []
def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)

# ---- host reference raster from src/font.h ----
src = open(f"{ROOT}/src/font.h").read()
body = src[src.index("font8x16"):]
glyphs = []
for line in body.splitlines():
    line = line.strip()
    if not line.startswith("{") or "0x" not in line: continue
    vals = [int(t, 0) for t in re.findall(r"0x[0-9a-fA-F]+", line.split("/*")[0])]
    if len(vals) == 16: glyphs.append(vals)
    if len(glyphs) == 95: break
assert len(glyphs) == 95, len(glyphs)
glyphs.append([0] * 16)  # C array [96]: last row zero-filled
TEST_PAGE = ("Alex OS print test\n"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789\n"
    "The quick brown fox jumps over the lazy dog.\n"
    "PWG Raster 300dpi A4 monochrome strip rasterizer.\n"
    "PCL LPT 9100 IPP backends.\n")
W, H, MARGIN, CELLW, CELLH, SCALE = 2480, 3508, 150, 32, 64, 4
lines = []
cur = ""
for ch in TEST_PAGE:
    if ch == "\n" or len(cur) >= 68:
        lines.append(cur); cur = "" if ch == "\n" else ch
    else: cur += ch
if cur: lines.append(cur)
ref = bytearray((W + 7) // 8 * H)
for li, line in enumerate(lines[:50]):
    for ci, ch in enumerate(line):
        g = glyphs[ord(ch) - 32]
        for gr in range(16):
            row = g[gr]
            for gc in range(8):
                if row & (0x80 >> gc):
                    for sy in range(SCALE):
                        y = li * CELLH + gr * SCALE + sy
                        for sx in range(SCALE):
                            x = MARGIN + ci * CELLW + gc * SCALE + sx
                            ref[y * 310 + (x >> 3)] |= (0x80 >> (x & 7))
ref = bytes(ref)

# ---- IPP fixture ----
result = {}
def fixture():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", 8631)); srv.listen(1)
    conn, _ = srv.accept()
    data = b""
    while b"\r\n\r\n" not in data:
        chunk = conn.recv(4096)
        if not chunk: break
        data += chunk
    head, rest = data.split(b"\r\n\r\n", 1)
    clen = 0
    for line in head.split(b"\r\n"):
        if line.lower().startswith(b"content-length:"):
            clen = int(line.split(b":", 1)[1].strip())
    body = rest
    while len(body) < clen:
        chunk = conn.recv(65536)
        if not chunk: break
        body += chunk
    result["http_ok"] = head.startswith(b"POST /ipp/print ")
    result["ctype"] = b"image/pwg-raster" in head
    # IPP envelope: version(2) op(2) id(4), then attributes, 0x03 end, then doc
    result["ipp_ver"] = body[:2] == b"\x01\x01"
    result["ipp_op"] = body[2:4] == b"\x00\x02"
    eoa = body.find(b"\x03", 8)
    doc = body[eoa + 1:]
    result["sync"] = doc[:4] == b"RaS2"
    hdr = doc[4:4 + 1796]
    def be32(o): return int.from_bytes(hdr[o:o + 4], "big")
    result["hdr_fields"] = {"PwgRaster": hdr[:9] == b"PwgRaster", "res300": be32(276) == 300,
        "w": be32(372), "h": be32(376), "bpc": be32(384), "bpp": be32(388),
        "bpl": be32(392), "cs": be32(400), "ncol": be32(420),
        "psname": hdr[1732:1732 + 16], "psname_nul": hdr[1732 + 16]}
    result["hdr"] = (result["hdr_fields"]["PwgRaster"] and result["hdr_fields"]["res300"]
                     and be32(372) == 2480 and be32(376) == 3508 and be32(384) == 1 and be32(388) == 1
                     and be32(392) == 310 and be32(400) == 3 and be32(420) == 1
                     and hdr[1732:1732 + 16] == b"iso_a4_210x297mm" and hdr[1732 + 16] == 0)
    # PackBits unpack (mirror of pwgraster unpack_page, 1bpp chunk=1)
    img = doc[4 + 1796:]
    pos = 0; out = bytearray(); lines_done = 0
    try:
        while lines_done < 3508:
            rep = img[pos] + 1; pos += 1
            line = bytearray(); 
            while len(line) < 310:
                cnt = img[pos]; pos += 1
                if cnt < 128:
                    n = cnt + 1; b = img[pos]; pos += 1
                    line.extend([b] * n)
                else:
                    n = 257 - cnt
                    line.extend(img[pos:pos + n]); pos += n
            for _ in range(rep):
                out.extend(line); lines_done += 1
        result["bitmap"] = bytes(out) == ref
    except Exception as e:
        result["bitmap"] = False; result["err"] = repr(e)
    # IPP successful-ok response
    conn.sendall(b"\x01\x01\x00\x00\x00\x00\x00\x01\x03")
    conn.close(); srv.close()
threading.Thread(target=fixture, daemon=True).start()

p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
    "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
    "-display", "none", "-serial", f"file:{log}", "-monitor", f"unix:{sockp},server=on,wait=off",
    "-no-reboot"], stdout=open(f"{TMP}/qemu.stderr", "wb"), stderr=subprocess.STDOUT)

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); self.s.connect(path); self.drain()
    def drain(self):
        self.s.settimeout(0.25)
        try:
            while True:
                if not self.s.recv(65536): break
        except OSError: pass
    def cmd(self, c, wait=0.2):
        self.s.sendall((c + "\n").encode()); time.sleep(wait); self.drain()

time.sleep(1)
mon = Mon(sockp)
def serial(): return open(log, "rb").read().decode(errors="replace") if os.path.exists(log) else ""
def wait_for(marker, timeout=90):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial(): return True
        time.sleep(0.3)
    return False
KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus', ':': 'shift-semicolon'}
def keyname(ch):
    if ch in KEYMAP: return KEYMAP[ch]
    if ch.isupper(): return 'shift-' + ch.lower()
    return ch
def type_text(text, ret=True):
    for ch in text: mon.cmd(f"sendkey {keyname(ch)}", 0.09)
    if ret: mon.cmd("sendkey ret", 0.6)

try:
    check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 90))
    type_text("printipp 10.0.2.2:8631 /ipp/print")
    ok = wait_for("[PRINT] ipp status=", 90)
    check("IPP_STATUS_MARKER", ok)
    time.sleep(1.0)
    check("IPP_HTTP", result.get("http_ok") is True)
    check("IPP_CTYPE", result.get("ctype") is True)
    check("IPP_ENVELOPE", result.get("ipp_ver") is True and result.get("ipp_op") is True)
    check("PWG_SYNC", result.get("sync") is True)
    check("PWG_HEADER", result.get("hdr") is True)
    check("PWG_BITMAP", result.get("bitmap") is True)
    if result.get("hdr") is not True: print("  hdr_fields:", result.get("hdr_fields"), flush=True)
    if result.get("bitmap") is not True: print("  fixture:", result, flush=True)
    print(f"QEMU O36H TEST: {'PASS' if all(checks) else 'FAIL'} ({sum(checks)}/{len(checks)} checks)", flush=True)
finally:
    p.terminate()
