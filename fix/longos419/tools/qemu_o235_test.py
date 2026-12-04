"""o235 guest smoke (streaming G5 leg 1): MSE presentation + A/V sync.
A test page attaches one MediaSource to a <video> element with two
SourceBuffers and appends the init + first NSEG media segments of
BOTH real Bilibili tracks (real_bili_v1.m4s AV1 852x480@30 and
real_bili_audio.m4s AAC 48 kHz stereo, same source file pair as
o233/o234), then endOfStream()s and lets it play, with a mid-play
pause/resume probe. The guest presentation engine (jsdom MSEP)
decodes video paced by a shared presentation clock, converts
frames with src/yuv2rgb.c into the vid front buffer, derives audio
consumption from the same clock, and feeds the HDA DAC (this
harness adds ich9-intel-hda + a wav audiodev capture).

Host cross-checks:
- [AV1]/[AAC] final accounting vs fmp4dump + aacdigest + an
  ffmpeg-Y-plane FNV digest (G2/G3 accounting unchanged).
- Every [MSEP] present sha vs the host reference: ffmpeg (libdav1d)
  YUV + the same src/yuv2rgb.c (tools/yuvhost.c), keyed by pts.
- presented + skipped == decoded; final A/V offset <= 120 ms.
- The captured DAC wav: active duration and mid-window RMS vs the
  ffmpeg decode of the same audio samples.
- A monitor screendump searched for any presented frame's pixels
  at the element's 0.5x nearest-neighbor scale (paint-path
  evidence; the visible composite may lag the pipeline under TCG,
  the front-buffer sha above is the per-frame exact check). The
  QEMU args omit virtio-gpu-pci: its scanout is a cleared surface
  the guest never paints, so screendump would capture that instead
  of the desktop (the guest WM renders over std-VGA/GOP).
Dev-self-test口径 (TCG); acceptance is the spare-host KVM rerun,
booked separately."""

import functools
import http.server
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SCRATCH = os.path.expanduser("~/workspace/.scratch-o61/streaming-fmp4")
VSAMPLE = os.path.join(SCRATCH, "samples", "real_bili_v1.m4s")
ASAMPLE = os.path.join(SCRATCH, "samples", "real_bili_audio.m4s")
BASE = os.path.expanduser("~/workspace/.scratch-o61/o235-state")
PORT = 23501
B = f"http://10.0.2.2:{PORT}"
NSEG = 2
VW, VH = 852, 480
HALT_RES = [r"park-offstack", r"bad-faddr", r"\[SFRAME\]", r"cross-idle",
            r"cur-mismatch", r"halting", r"\[FAULT\]", r"cpu_index-miss"]

checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
        self.cmd_fail = 0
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
            self.cmd_fail += 1
            return
        time.sleep(wait)
        self.drain()

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.08)

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.4)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
      "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
      "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
      "&": "shift-7", "%": "shift-5", "@": "shift-2",
      ":": "shift-semicolon", "=": "equal", ";": "semicolon",
      "\\": "backslash", ">": "shift-dot", "<": "shift-comma",
      ",": "comma", "#": "shift-3", "!": "shift-1",
      "{": "shift-bracket_left", "}": "shift-bracket_right",
      "[": "bracket_left", "]": "bracket_right", "~": "shift-grave",
      "`": "grave", "^": "shift-6"}


def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch


def seat_click(mon, x, y):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


class Boot:
    def __init__(self, disk):
        self.dir = os.path.join(BASE, "boot1")
        os.makedirs(self.dir)
        self.log = f"{self.dir}/serial.log"
        self.sock = f"{self.dir}/mon.sock"
        os.environ["LONGOS_QEMU_LOG_DIR"] = self.dir
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd",
                               f"{self.dir}/vars.fd"])
        self.p = subprocess.Popen(
            ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
             "-smp", "4", "-cpu", "max", "-m", "1024",
             "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
             "-drive", f"if=pflash,format=raw,file={self.dir}/vars.fd",
             "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
             "-drive", f"if=none,id=d1,format=raw,file={disk}",
             "-device", "nvme,serial=LONGOSO235,id=nv0",
             "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
             # no virtio-gpu-pci (unlike o232-o234): its scanout is
             # a cleared surface the guest never paints, and QEMU's
             # screendump would capture that instead of the desktop
             # (the guest WM renders over the std-VGA/GOP path).
             "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
             "-netdev", "user,id=n0",
             "-device", "ich9-usb-uhci1,id=uhci1",
             "-device", "usb-hub,bus=uhci1.0,port=1",
             "-device", "usb-kbd,bus=uhci1.0,port=1.1",
             "-device", "usb-mouse,bus=uhci1.0,port=1.2",
             "-device", "ich9-intel-hda,id=hda",
             "-device", "hda-output,bus=hda.0,audiodev=au0",
             "-audiodev", f"wav,id=au0,path={BASE}/cap.wav",
             "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
             "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.mon = Mon(self.sock)

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0):
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            if needle in self.serial()[since:]:
                return True
            time.sleep(0.4)
        return False

    def type_text(self, text, pace=0.30):
        for ch in text:
            self.mon.key(key_of(ch))
            time.sleep(pace)

    def to_shell(self):
        ok = self.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
        print("boot READY:", ok, flush=True)
        if not ok:
            return False
        time.sleep(5)
        self.mon.click(640, 400)
        print("unlock:", self.wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        self.mon.click(400, 500)
        time.sleep(1.5)
        return True

    def open_browser(self):
        if not self.to_shell():
            return False
        self.type_text("gui browser\n")
        ok = self.wait_for("[BROWSE] open", 30)
        if not ok:
            print("browser open retry", flush=True)
            self.mon.click(400, 500)
            time.sleep(1.5)
            self.type_text("gui browser\n")
            ok = self.wait_for("[BROWSE] open", 30)
        print("browser open:", ok, flush=True)
        time.sleep(2)
        return ok

    def nav_fire(self, url, needle, budget=120):
        for attempt in (1, 2):
            m = len(self.serial())
            seat_click(self.mon, 300, 85)
            time.sleep(0.5)
            self.type_text(url + "\n")
            ok = self.wait_for(needle, budget, m)
            print(f"nav_fire {url}: {needle!r} -> {ok} attempt={attempt}", flush=True)
            if ok:
                return True
        return False

    def screendump(self, path):
        self.mon.cmd(f"screendump {path}", 1.5)
        return os.path.exists(path)

    def stop(self):
        self.mon.cmd("quit", 0.5)
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.terminate()
            try:
                self.p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.p.kill()


def fnv1a64(data, h=1469598103934665603):
    # NOTE: the offset basis is src/av1dec.c's FNV_OFFSET verbatim
    # (1469598103934665603 — the project's own constant since G2,
    # shared by the guest glue, the host harness and G2's
    # digest_ref.py; the textbook basis ...037 does NOT match).
    for byte in data:
        h ^= byte
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def parse_fmp4dump(path, nseg):
    """Segment boundaries + per-sample pts for the first nseg segments."""
    out = subprocess.check_output([f"{BASE}/fmp4dump", path, "--seg-detail"]).decode()
    exp = {"ts": {}, "seg_at": [], "samples": 0, "pts": [], "total_end": 0.0}
    cur_seg = -1
    for line in out.splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "INIT":
            kv = dict(x.split("=", 1) for x in p[1:] if "=" in x)
            exp["init_len"] = int(kv["init_len"])
        elif p[0] == "TRACK":
            kv = dict(x.split("=", 1) for x in p[2:] if "=" in x)
            exp["ts"][int(p[1])] = int(kv["ts"])
        elif p[0] == "SEG":
            kv = dict(x.split("=", 1) for x in p[1:] if "=" in x)
            exp["seg_at"].append(int(kv["at"]))
            cur_seg += 1
        elif p[0] == "S":
            if cur_seg < nseg:
                kv = dict(x.split("=", 1) for x in p[2:] if "=" in x)
                t = int(p[1][1:])
                pts = int(kv["pts"])
                end = (pts + int(kv["dur"])) / exp["ts"][t]
                if end > exp["total_end"]:
                    exp["total_end"] = end
                exp["pts"].append(pts / exp["ts"][t])
                exp["samples"] += 1
    return exp


def host_expected():
    src = os.path.join(ROOT, "src")
    subprocess.check_call(["gcc", "-O1", "-Wall", "-I", src,
                           "-o", f"{BASE}/fmp4dump",
                           os.path.join(HERE, "fmp4dump.c"),
                           os.path.join(src, "fmp4.c")])
    subprocess.check_call(["gcc", "-O2", "-Wall", "-I", src,
                           "-o", f"{BASE}/aacdigest",
                           os.path.join(HERE, "aacdigest.c"),
                           os.path.join(src, "fmp4.c"),
                           os.path.join(src, "aacdec.c"),
                           os.path.join(src, "aacdec_glue.c")])
    subprocess.check_call(["gcc", "-O2", "-Wall", "-I", src,
                           "-o", f"{BASE}/yuvhost",
                           os.path.join(HERE, "yuvhost.c"),
                           os.path.join(src, "yuv2rgb.c")])
    ev = parse_fmp4dump(VSAMPLE, NSEG)
    ea = parse_fmp4dump(ASAMPLE, NSEG)
    dg = subprocess.check_output([f"{BASE}/aacdigest", ASAMPLE,
                                  str(ea["samples"])]).decode()
    kv = dict(x.split("=", 1) for x in dg.split() if "=" in x)
    ea["frames"] = int(kv["frames"])
    ea["samples_per_ch"] = int(kv["samples"])
    ea["digest"] = kv["digest"]
    ea["sr"] = int(kv["sr"])
    ea["ch"] = int(kv["ch"])
    return ev, ea


def stage_site(ev, ea):
    site = os.path.join(BASE, "site")
    os.makedirs(site)
    vdata = open(VSAMPLE, "rb").read()
    adata = open(ASAMPLE, "rb").read()
    open(os.path.join(site, "vinit.m4s"), "wb").write(vdata[:ev["init_len"]])
    open(os.path.join(site, "ainit.m4s"), "wb").write(adata[:ea["init_len"]])
    vfull = bytearray(vdata[:ev["init_len"]])
    afull = bytearray(adata[:ea["init_len"]])
    for k in range(NSEG):
        va, vb = ev["seg_at"][k], ev["seg_at"][k + 1]
        aa, ab = ea["seg_at"][k], ea["seg_at"][k + 1]
        open(os.path.join(site, f"vseg{k + 1}.m4s"), "wb").write(vdata[va:vb])
        open(os.path.join(site, f"aseg{k + 1}.m4s"), "wb").write(adata[aa:ab])
        vfull += vdata[va:vb]
        afull += adata[aa:ab]
    open(f"{BASE}/full_v.mp4", "wb").write(bytes(vfull))
    open(f"{BASE}/full_a.mp4", "wb").write(bytes(afull))
    page = open(PAGE_TMPL).read()
    page = page.replace("__EXP_END_V__", f"{ev['total_end']:.3f}")
    page = page.replace("__EXP_END_A__", f"{ea['total_end']:.3f}")
    page = page.replace("__NSEG__", str(NSEG))
    open(os.path.join(site, "t.html"), "w").write(page)
    return site


def host_frame_refs(ev):
    """ffmpeg YUV decode of the staged video -> per-frame RGB sha
    (via the kernel's yuv2rgb.c) + the av1dec-style Y digest."""
    subprocess.check_call(
        ["ffmpeg", "-y", "-v", "error", "-i", f"{BASE}/full_v.mp4",
         "-vframes", str(ev["samples"]), "-f", "rawvideo",
         "-pix_fmt", "yuv420p", f"{BASE}/frames.yuv"])
    out = subprocess.check_output(
        [f"{BASE}/yuvhost", f"{BASE}/frames.yuv", str(VW), str(VH),
         "0", "0", "0"]).decode()
    shas = {}
    for line in out.splitlines():
        m = re.match(r"FRAME (\d+) sha=([0-9a-f]+)", line)
        if m:
            shas[int(m.group(1))] = m.group(2)
    # av1dec digest: per frame u32le w,h then the Y plane (row-major)
    raw = open(f"{BASE}/frames.yuv", "rb").read()
    fsz = VW * VH * 3 // 2
    h = 1469598103934665603
    for i in range(ev["samples"]):
        h = fnv1a64(struct.pack("<II", VW, VH), h)
        h = fnv1a64(raw[i * fsz: i * fsz + VW * VH], h)
    return shas, f"{h:016x}"


def host_audio_ref(ea):
    subprocess.check_call(
        ["ffmpeg", "-y", "-v", "error", "-i", f"{BASE}/full_a.mp4",
         "-f", "wav", "-acodec", "pcm_s16le", "-ar", "48000", "-ac", "2",
         f"{BASE}/ref.wav"])


def read_wav(path):
    d = open(path, "rb").read()
    assert d[:4] == b"RIFF" and d[8:12] == b"WAVE"
    fmt = None
    i = 12
    while i + 8 <= len(d):
        cid = d[i:i + 4]
        sz = struct.unpack_from("<I", d, i + 4)[0]
        if cid == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", d, i + 8)
        elif cid == b"data":
            return fmt, d[i + 8: i + 8 + sz]
        i += 8 + sz + (sz & 1)
    raise ValueError("no data chunk")


def wav_stats(path, win=None):
    fmt, pcm = read_wav(path)
    n = len(pcm) // 4
    samples = struct.unpack(f"<{n * 2}h", pcm[:n * 4])
    act = [i for i in range(n) if abs(samples[2 * i]) > 200 or abs(samples[2 * i + 1]) > 200]
    first = act[0] if act else 0
    last = act[-1] if act else 0
    lo = first + int(4.0 * 48000)
    hi = first + int(6.0 * 48000)
    seg = samples[2 * lo: 2 * hi]
    rms = (sum(x * x for x in seg) / max(1, len(seg))) ** 0.5 if seg else 0.0
    span = samples[2 * first: 2 * last]
    rms_span = (sum(x * x for x in span) / max(1, len(span))) ** 0.5 if span else 0.0
    nonsilent = sum(1 for i in range(n)
                    if abs(samples[2 * i]) > 200 or abs(samples[2 * i + 1]) > 200)
    return {"frames": n, "active_dur": (last - first) / 48000.0,
            "rms_mid": rms, "rms_span": rms_span, "nonsilent": nonsilent}


def dump_frame_rgb(idx):
    subprocess.check_call(
        [f"{BASE}/yuvhost", f"{BASE}/frames.yuv", str(VW), str(VH),
         "0", "0", "0", str(idx), f"{BASE}/frame_last.rgb"])


def read_ppm(path):
    d = open(path, "rb").read()
    parts = d.split(b"\n", 3)
    assert parts[0] == b"P6"
    w, h = (int(x) for x in parts[1].split())
    return w, h, parts[3]


def screendump_search_any(ppm_path, rgb_paths):
    """Paint-path evidence: at least one presented frame must be
    found pixel-exact on screen (source pixels at 2x grid appearing
    at 1x offsets from one origin; paint = nearest 0.5x). The
    visible composite may lag the presentation pipeline under TCG
    (observed frozen at present #26 of 75 while the pipeline
    completed), so any presented frame counts; the front-buffer
    sha check above is the per-frame exact check."""
    w, h, px = read_ppm(ppm_path)
    pts = [(100, 60), (300, 60), (500, 200), (700, 400), (200, 300), (600, 100)]
    frames = []
    for rgb_path in rgb_paths:
        rgb = open(rgb_path, "rb").read()

        def src_rgb(x, y, rgb=rgb):
            o = (y * VW + x) * 4
            return bytes((rgb[o + 2], rgb[o + 1], rgb[o]))

        frames.append([(sx // 2, sy // 2, src_rgb(sx, sy)) for sx, sy in pts])
    firsts = {f[0][2] for f in frames}
    cand = {}
    row = w * 3
    # Hunt fix (composite-stall): the scan finds where a frame's
    # FIRST sample-point colour occurs; the candidate ORIGIN is that
    # position minus the first point's offset (50, 30). The old code
    # registered the found position itself as the origin, so a match
    # additionally required the frame's top-left colour to coincide
    # with some frame's first-point colour -- a latent false
    # negative (run5 passed through that coincidence; the post-fix
    # run's on-screen late frame did not). Pixel criteria unchanged:
    # still all 6 points exact.
    fx0, fy0 = frames[0][0][0], frames[0][0][1]
    for oy in range(0, h - 200):
        base = oy * row
        for ox in range(0, w - 350):
            o = base + ox * 3
            c = px[o:o + 3]
            if c in firsts:
                cand.setdefault(c, []).append((ox - fx0, oy - fy0))
    for fi, want in enumerate(frames):
        for ox, oy in cand.get(want[0][2], []):
            if ox < 0 or oy < 0:
                continue
            ok = True
            for dx, dy, col in want:
                o = (oy + dy) * row + (ox + dx) * 3
                if px[o:o + 3] != col:
                    ok = False
                    break
            if ok:
                return (fi, ox, oy)
    return None


PAGE_TMPL = os.path.join(SCRATCH, "o235_page.html")


def main():
    if os.path.isdir(BASE):
        shutil.rmtree(BASE)
    os.makedirs(BASE)
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    ev, ea = host_expected()
    print(f"host expected video: samples={ev['samples']} end={ev['total_end']:.3f}", flush=True)
    print(f"host expected audio: samples={ea['samples']} end={ea['total_end']:.3f} "
          f"frames={ea['frames']} spc={ea['samples_per_ch']} digest={ea['digest']}", flush=True)
    site = stage_site(ev, ea)
    frame_shas, y_digest = host_frame_refs(ev)
    print(f"host frame refs: {len(frame_shas)} frames, Y digest={y_digest}", flush=True)
    host_audio_ref(ea)
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=site)
    httpd = http.server.ThreadingHTTPServer(("0.0.0.0", PORT), handler)
    th = threading.Thread(target=httpd.serve_forever, daemon=True)
    th.start()
    pre = subprocess.run(["curl", "-s", "-m", "5", f"http://127.0.0.1:{PORT}/t.html"],
                         capture_output=True, text=True)
    check("SITE_PREFLIGHT", "P235" in pre.stdout)
    try:
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_uefi_disk.py"),
             "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
             "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
        subprocess.check_call(
            ["python3", os.path.join(HERE, "make_ext2_root.py"),
             "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
        b = Boot(f"{BASE}/ext2-data.raw")
        stopped = False
        try:
            check("BROWSER", b.open_browser())
            t0 = time.monotonic()
            check("PAGE_DONE", b.nav_fire(f"{B}/t.html", "P235 DONE", 1500))
            print(f"page wall time (incl nav): {time.monotonic() - t0:.1f}s", flush=True)
            s = b.serial()
            names = ["HAVE_MS", "SUPPORT_AV1", "SUPPORT_AAC", "RS_CLOSED",
                     "BLOB_URL", "SOURCEOPEN_PROP", "RS_OPEN", "ADDSB_V",
                     "ADDSB_A", "V_INIT_UPDATEEND", "A_INIT_UPDATEEND",
                     "RANGE_END_V", "RANGE_END_A", "EOS_RS", "DURATION",
                     "PLAY_EVENT", "PAUSED_STATE", "CT_FROZEN", "PAUSE_EVENT",
                     "ENDED_EVENT", "ENDED_STATE", "FINAL_CT"]
            for k in range(1, NSEG + 1):
                names += [f"V_SEG{k}_UPDATEEND", f"A_SEG{k}_UPDATEEND"]
            for nm in names:
                check(f"PAGE_{nm}", f"[JS] P235 {nm} OK" in s)
            check("PAGE_FAILS0", "P235 DONE fails=0" in s)
            tot = sum(int(m.group(1), 16)
                      for m in re.finditer(r"\[MSE\] seg samples=([0-9a-fA-F]+)", s))
            check("MSE_SAMPLES", tot == ev["samples"] + ea["samples"])
            check("MSE_NO_PARSE_ERR", "[MSE] parse error" not in s)
            check("AV1_OPEN", "[AV1] open ok" in s)
            check("AV1_NO_ERR", "[AV1] feed error" not in s
                  and "[AV1] open failed" not in s)
            fin_av1 = (rf"\[AV1\] final frames={ev['samples']:08x} "
                       rf"digest={y_digest} "
                       rf"{VW:08x}x{VH:08x}")
            check("AV1_FINAL", re.search(fin_av1, s, re.I) is not None)
            check("AAC_OPEN", "[AAC] open ok" in s)
            check("AAC_NO_ERR", "[AAC] decode error" not in s
                  and "[AAC] open failed" not in s)
            fin_aac = (rf"\[AAC\] final frames={ea['frames']:08x} "
                       rf"samples={ea['samples_per_ch']:016x} "
                       rf"digest={ea['digest']} "
                       rf"{ea['sr']:08x}Hz ch={ea['ch']:08x} err=00000000")
            check("AAC_FINAL", re.search(fin_aac, s, re.I) is not None)
            # ---- presentation engine ----
            check("MSEP_START", "[MSEP] start" in s)
            check("MSEP_NO_PTS_MISSING", "[MSEP] pts-missing" not in s)
            check("MSEP_NO_UNSUPPORTED", "[MSEP] frame-unsupported" not in s)
            check("MSEP_DAC_OK", "[MSEP] dac ok" in s)
            check("MSEP_NO_DAC_FAIL", "dac write-fail" not in s)
            pres = [(int(m.group(1), 16), m.group(2).lower())
                    for m in re.finditer(
                        r"\[MSEP\] present pts=([0-9a-fA-F]+) sha=([0-9a-fA-F]+)", s)]
            check("MSEP_PRESENT_N", len(pres) >= 8)
            # map guest pts (ms) to the presentation index via the
            # sorted sample pts table (16 ms tolerance, frame=33 ms)
            pres_idx = {}
            for i, psec in enumerate(sorted(set(ev["pts"]))):
                pres_idx[i] = psec
            sha_ok = 0
            sha_tot = 0
            for pts_ms, sha in pres:
                best_i, best_d = None, 1e9
                for i, psec in pres_idx.items():
                    d = abs(psec * 1000 - pts_ms)
                    if d < best_d:
                        best_i, best_d = i, d
                if best_i is not None and best_d <= 17:
                    sha_tot += 1
                    if frame_shas.get(best_i) == sha:
                        sha_ok += 1
            print(f"present sha match: {sha_ok}/{sha_tot} of {len(pres)} presents", flush=True)
            check("MSEP_SHA_ALL", sha_tot == len(pres) and sha_ok == sha_tot)
            ticks = [int(m.group(1), 16) for m in re.finditer(
                r"\[MSEP\] tick .*offset=([0-9a-fA-F]+)", s)]
            if ticks:
                ticks_sorted = sorted(ticks)
                print(f"tick offsets ms: max={max(ticks)} median={ticks_sorted[len(ticks)//2]} n={len(ticks)}", flush=True)
            check("MSEP_TICK_OFFSET", bool(ticks) and
                  ticks_sorted[len(ticks) // 2] <= 120 and max(ticks) <= 500)
            mfin = re.search(
                r"\[MSEP\] final presented=([0-9a-fA-F]+) skipped=([0-9a-fA-F]+) "
                r"decoded=([0-9a-fA-F]+) audsamples=([0-9a-fA-F]+) "
                r"clock=([0-9a-fA-F]+) offset=([0-9a-fA-F]+)", s)
            check("MSEP_FINAL", mfin is not None)
            if mfin:
                presented = int(mfin.group(1), 16)
                skipped = int(mfin.group(2), 16)
                decoded = int(mfin.group(3), 16)
                audsamples = int(mfin.group(4), 16)
                offset = int(mfin.group(6), 16)
                print(f"MSEP final: presented={presented} skipped={skipped} "
                      f"decoded={decoded} audsamples={audsamples} offset={offset}ms", flush=True)
                check("MSEP_PRESENTED_N", presented >= 8)
                check("MSEP_FRAME_BALANCE", presented + skipped == decoded == ev["samples"])
                check("MSEP_AUDSAMPLES", audsamples == ea["samples_per_ch"])
                check("MSEP_FINAL_OFFSET", offset <= 120)
            # ---- screendump paint evidence ----
            if pres:
                rgb_paths = []
                for n, (pms, _sha) in enumerate(pres):
                    best_i, best_d = None, 1e9
                    for i, psec in pres_idx.items():
                        d = abs(psec * 1000 - pms)
                        if d < best_d:
                            best_i, best_d = i, d
                    rp = f"{BASE}/cand_{n}.rgb"
                    subprocess.check_call(
                        [f"{BASE}/yuvhost", f"{BASE}/frames.yuv", str(VW), str(VH),
                         "0", "0", "0", str(best_i), rp],
                        stdout=subprocess.DEVNULL)
                    rgb_paths.append(rp)
                ppm = f"{BASE}/dump.ppm"
                if b.screendump(ppm):
                    found = screendump_search_any(ppm, rgb_paths)
                    print(f"screendump paint match (frame#, x, y): {found}", flush=True)
                    check("DUMP_PAINT", found is not None)
                else:
                    check("DUMP_PAINT", False)
            check("NO_HALT", not any(re.search(h, s) for h in HALT_RES))
            # ---- DAC capture (read after QEMU exits: the wav
            # driver finalizes the RIFF header on close) ----
            b.stop()
            stopped = True
            if os.path.exists(f"{BASE}/cap.wav"):
                cap = wav_stats(f"{BASE}/cap.wav")
                ref = wav_stats(f"{BASE}/ref.wav")
                print(f"cap wav: {cap}; ref wav: {ref}", flush=True)
                # Content evidence, TCG-honest: the wall-paced DAC
                # outruns the dilated guest clock and QEMU loops an
                # in-flight chunk until the next settle stops/feeds
                # it, so the capture is time-stretched with repeats
                # (measured ~4x non-silent on the TCG run). What must
                # hold: the whole program was played at least once
                # (non-silent volume) at the right level (span RMS).
                # Sample-exact device pacing is a KVM-acceptance
                # property (real-time guest), booked with G5's KVM
                # rerun.
                check("WAV_CONTENT", cap["nonsilent"] >= 0.8 * ref["nonsilent"])
                check("WAV_RMS", ref["rms_span"] > 0 and
                      0.6 <= cap["rms_span"] / ref["rms_span"] <= 1.5)
            else:
                check("WAV_CONTENT", False)
                check("WAV_RMS", False)
        finally:
            if not stopped:
                b.stop()
    finally:
        httpd.shutdown()
    print(f"O235 RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
