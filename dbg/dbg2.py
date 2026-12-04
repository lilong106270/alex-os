import socket, subprocess, time, os, shutil
ROOT = "/home/hatch/workspace/longos-419/fix/longos419"; TMP = "/tmp/dbg-run"
shutil.rmtree(TMP, ignore_errors=True); os.makedirs(TMP)
subprocess.check_call(["python3", f"{ROOT}/tools/make_uefi_disk.py", "--efi", f"{ROOT}/build/BOOTX64.EFI", "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", f"{ROOT}/tools/make_nvme_test_disk.py", "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/OVMF_VARS.fd")
log = f"{TMP}/serial.log"; sockp = f"{TMP}/mon.sock"
p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-cpu", "qemu64", "-m", "512",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
    "-drive", f"if=pflash,format=raw,file={TMP}/OVMF_VARS.fd",
    "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
    "-drive", f"if=none,id=nvmedata,format=raw,file={TMP}/nvme-data.raw",
    "-device", "nvme,drive=nvmedata,serial=LONGOS419DATA",
    "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
    "-display", "none", "-serial", f"file:{log}", "-monitor", f"unix:{sockp},server=on,wait=off"],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
class Mon:
    def __init__(s, path):
        for _ in range(50):
            try: s.s = socket.socket(socket.AF_UNIX); s.s.connect(path); break
            except OSError: time.sleep(0.2)
        s.s.settimeout(10); s.buf = b""; s.drain()
    def drain(s):
        try:
            while True:
                d = s.s.recv(65536)
                if not d: break
                s.buf += d
        except socket.timeout: pass
    def cmd(s, c, wait=0.2):
        s.s.sendall((c + "\n").encode()); time.sleep(wait); s.drain()
        out = s.buf.decode(errors="replace"); s.buf = b""; return out
mon = Mon(sockp)
def serial():
    try: return open(log, errors="replace").read()
    except OSError: return ""
def wait_for(marker, timeout=60):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if marker in serial(): return True
        time.sleep(0.4)
    return False
KEYMAP = {' ': 'spc', '.': 'dot', '-': 'minus', '/': 'slash', ':': 'shift-semicolon'}
def keyname(ch):
    if 'a' <= ch <= 'z' or '0' <= ch <= '9': return ch
    if 'A' <= ch <= 'Z': return 'shift-' + ch.lower()
    return KEYMAP.get(ch, 'spc')
def type_text(text):
    for ch in text: mon.cmd(f"sendkey {keyname(ch)}", 0.05)
    mon.cmd("sendkey ret", 0.1)
print("boot:", wait_for("[NVMe STORAGE] READY", 90), flush=True)
type_text("jstest")
time.sleep(25)
s = serial()
i = s.find("[JS] smoke start")
print(s[i:] if i >= 0 else "no js output", flush=True)
p.terminate()
