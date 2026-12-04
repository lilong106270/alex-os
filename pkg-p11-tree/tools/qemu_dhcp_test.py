#!/usr/bin/env python3
"""DHCP unicast-reply test (NAS batch item 2).

Most home routers unicast the DHCP OFFER/ACK to yiaddr. The guest's
IPv4 input filter used to drop those (dst != my_ip, not broadcast),
so DHCP only ever worked against broadcast repliers (QEMU slirp).

Rig: the guest's rtl8139 hangs off a QEMU socket netdev (TCP stream)
connected to a fake DHCP server in this process. The server answers
DISCOVER/REQUEST with strictly UNICAST replies (eth dst = guest MAC,
IP dst = yiaddr). PASS = the guest prints the offered address.
"""
import os, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-dhcp-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
LOG = f"{TMP}/serial.log"
PORT = 12499
SRV_MAC = bytes([0x52, 0x54, 0x00, 0x00, 0x00, 0x01])
SRV_IP = bytes([10, 99, 0, 1])
YI_IP = bytes([10, 99, 0, 50])
MASK = bytes([255, 255, 255, 0])

checks = []
def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)

def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""

def wait_for(needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial():
            return True
        time.sleep(0.4)
    return False

def csum(data):
    if len(data) % 2:
        data += b"\x00"
    s = sum(struct.unpack(">%dH" % (len(data) // 2), data))
    s = (s >> 16) + (s & 0xFFFF)
    s += s >> 16
    return (~s) & 0xFFFF

def dhcp_reply(req, mtype):
    # req: full ethernet frame of the DISCOVER/REQUEST
    guest_mac = req[6:12]
    ip = req[14:]
    udp = ip[(ip[0] & 0xF) * 4:]
    bootp = udp[8:]
    xid = bootp[4:8]
    b = bytearray()
    b += b"\x02\x01\x06\x00" + xid + b"\x00" * 8
    b += YI_IP                      # yiaddr
    b += SRV_IP                     # siaddr
    b += b"\x00" * 4                # giaddr
    b += guest_mac + b"\x00" * 10   # chaddr
    b += b"\x00" * 64 + b"\x00" * 128
    b += b"\x63\x82\x53\x63"
    b += bytes([53, 1, mtype])
    b += bytes([1, 4]) + MASK
    b += bytes([3, 4]) + SRV_IP
    b += bytes([6, 4]) + SRV_IP
    b += bytes([51, 4]) + struct.pack(">I", 3600)
    b += bytes([54, 4]) + SRV_IP
    b += b"\xff"
    while len(b) % 2:
        b += b"\x00"
    udplen = 8 + len(b)
    udp_h = struct.pack(">HHHH", 67, 68, udplen, 0)
    pseudo = SRV_IP + YI_IP + struct.pack(">BBH", 0, 17, udplen)
    ucs = csum(pseudo + udp_h + bytes(b))
    udp_h = struct.pack(">HHHH", 67, 68, udplen, ucs)
    totlen = 20 + udplen
    ip_h = struct.pack(">BBHHHBBH", 0x45, 0, totlen, 0x1234, 0, 64, 17, 0) + SRV_IP + YI_IP
    ics = csum(ip_h)
    ip_h = struct.pack(">BBHHHBBH", 0x45, 0, totlen, 0x1234, 0, 64, 17, ics) + SRV_IP + YI_IP
    return guest_mac + SRV_MAC + b"\x08\x00" + ip_h + udp_h + bytes(b)

def is_dhcp(frame, want):
    if len(frame) < 14 + 20 + 8 + 240:
        return False
    if frame[12:14] != b"\x08\x00":
        return False
    ip = frame[14:]
    if ip[9] != 17:
        return False
    udp = ip[(ip[0] & 0xF) * 4:]
    if struct.unpack(">H", udp[2:4])[0] != 67:
        return False
    bootp = udp[8:]
    if bootp[0] != 1:
        return False
    i = bootp.find(b"\x63\x82\x53\x63")
    if i < 0:
        return False
    opts = bootp[i + 4:]
    j = 0
    while j + 2 < len(opts) and opts[j] != 255:
        if opts[j] == 53:
            return opts[j + 2] == want
        j += 2 + opts[j + 1] if opts[j] != 0 else 1
    return False

def serve():
    ls = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("127.0.0.1", PORT))
    ls.listen(1)
    conn, _ = ls.accept()
    buf = b""
    while True:
        try:
            chunk = conn.recv(65536)
        except OSError:
            return
        if not chunk:
            return
        buf += chunk
        while len(buf) >= 4:
            (n,) = struct.unpack(">I", buf[:4])
            if len(buf) < 4 + n:
                break
            frame, buf = buf[4:4 + n], buf[4 + n:]
            rep = None
            if is_dhcp(frame, 1):
                rep = dhcp_reply(frame, 2)
            elif is_dhcp(frame, 3):
                rep = dhcp_reply(frame, 5)
            if rep:
                conn.sendall(struct.pack(">I", len(rep)) + rep)

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    th = threading.Thread(target=serve, daemon=True)
    th.start()
    time.sleep(0.5)
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
            "-device", "nvme,serial=LONGOSDHCP,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0",
            "-netdev", f"socket,id=n0,connect=127.0.0.1:{PORT}",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        check("MOUNTED", wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240))
        got = wait_for("[NET] dhcp ip=10.99.0.50", 60)
        check("DHCP_UNICAST_IP", got)
        if not got:
            print("dhcp lines:", [l for l in serial().splitlines() if "dhcp" in l], flush=True)
    finally:
        p.kill()
    print(f"DHCP RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1

if __name__ == "__main__":
    sys.exit(main())
