#!/usr/bin/env python3
"""o224 acceptance: receive-side IP-header + UDP checksum verification.

QEMU slirp cannot emit a bad-checksum packet, so -- as in o222 --
this harness uses `-netdev socket` (TCP listen mode, length-prefixed
frames; the UDP datagram mode is unusable in this sandbox: host UDP
sendto is EPERM even on loopback) with a Python crafted-frame peer
that is the guest's whole network: DHCP server, ARP responder and a
UDP sender at 10.9.9.1:9091.

Guest side is probe224 (/p224 via lxrun), bound to UDP 9090. It
sends READY; the peer then sends a scripted sequence (1.5 s apart):

  "U-ONE"         good IP cksum, good UDP cksum       -> must arrive
  "U-TWO-BAD"     good IP cksum, UDP field corrupted  -> dropped
                  (serial [UDP] BADCKSUM n=1)
  "U-TWO"         clean retransmit                    -> must arrive
  "U-THREE-BADIP" IP header cksum corrupted, good UDP -> dropped at
                  the IP layer (serial [IP] BADCKSUM n=1; the UDP
                  counter must NOT move)
  "U-THREE"       clean retransmit                    -> must arrive
  "U-FOUR-ZERO"   UDP checksum field 0 (not computed) -> must arrive
  "U-FIVE-BADP"   payload byte flipped after the UDP  -> dropped
                  checksum was computed (stale cksum)   ([UDP] n=2)
  "U-FIVE"        clean retransmit                    -> must arrive

The probe exact-matches the received sequence, so a leaked bad
datagram desyncs it and fails. A 127.0.0.1 UDP self-exchange then
proves loopback is not falsely dropped. Finally the shell `tcpcksum`
command must report [IP] badcksum=00000001, [UDP] badcksum=00000002
and [TCP] badcksum=00000000 on serial.
"""
import os, re, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o224-",
                       dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
CHECKS = []

def check(name, ok):
    CHECKS.append((name, ok))
    print(f"[{'PASS' if ok else 'FAIL'}] {name}", flush=True)

PEER_MAC = bytes([0x52, 0x54, 0x00, 0x99, 0x09, 0x01])
PEER_IP = "10.9.9.1"
GUEST_IP = "10.9.9.15"
BCAST_MAC = b"\xff" * 6

def ipb(s):
    return socket.inet_aton(s)

def cksum(data):
    if len(data) & 1:
        data += b"\0"
    s = 0
    for i in range(0, len(data), 2):
        s += (data[i] << 8) | data[i + 1]
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return (~s) & 0xFFFF

def bad_variant(good_field, validate):
    """Return a nonzero checksum-field value that does NOT validate."""
    for cand in (good_field ^ 0xFFFF, (good_field + 1) & 0xFFFF,
                 (good_field + 0x1111) & 0xFFFF, 0xDEAD, 0x1234):
        if cand != 0 and not validate(cand):
            return cand
    raise RuntimeError("no bad variant found")

class Peer:
    # Transport: QEMU socket netdev in TCP listen mode; frames carry
    # a 4-byte big-endian length prefix (see o222 for why not UDP).
    def __init__(self):
        self.s = None
        self.rbuf = b""
        self.guest_mac = None
        self.stop = False
        self.lock = threading.Lock()
        self.ip_id = 1
        self.events = []
        self.seq_started = False
        self.seq_done = False

    def log(self, msg):
        with self.lock:
            self.events.append(msg)
        print("[peer]", msg, flush=True)

    # ---- frame builders ----
    def send_frame(self, eth_dst, eth_type, payload):
        f = eth_dst + PEER_MAC + struct.pack(">H", eth_type) + payload
        try:
            self.s.sendall(struct.pack(">I", len(f)) + f)
        except OSError:
            pass

    def send_ip(self, dst_ip, proto, payload, dst_mac=None, corrupt_ip=False):
        hdr = struct.pack(">BBHHHBBH", 0x45, 0, 20 + len(payload),
                          self.ip_id, 0, 64, proto, 0) + ipb(PEER_IP) + ipb(dst_ip)
        self.ip_id += 1
        good = cksum(hdr)
        field = good
        if corrupt_ip:
            def validates(cand):
                h = hdr[:10] + struct.pack(">H", cand) + hdr[12:]
                return cksum(h) == 0
            field = bad_variant(good, validates)
        hdr = hdr[:10] + struct.pack(">H", field) + hdr[12:]
        self.send_frame(dst_mac or self.guest_mac or BCAST_MAC, 0x0800, hdr + payload)

    def udp_dgram(self, payload_text, mode):
        payload = payload_text.encode()
        seg = struct.pack(">HHHH", 9091, 9090, 8 + len(payload), 0) + payload
        pseudo = ipb(PEER_IP) + ipb(GUEST_IP) + struct.pack(">BBH", 0, 17, len(seg))
        if mode == "zero":
            field = 0
        else:
            good = cksum(pseudo + seg)
            if good == 0:
                good = 0xFFFF          # keep the good case unambiguous
            if mode == "good":
                field = good
            elif mode == "field":
                def validates(cand):
                    s2 = seg[:6] + struct.pack(">H", cand) + seg[8:]
                    return cksum(pseudo + s2) == 0
                field = bad_variant(good, validates)
            elif mode == "payload":
                field = good
                seg = seg[:8] + bytes([seg[8] ^ 0x01]) + seg[9:]
            else:
                raise ValueError(mode)
        seg = seg[:6] + struct.pack(">H", field) + seg[8:]
        self.send_ip(GUEST_IP, 17, seg)
        self.log(f"udp sent {payload_text!r} mode={mode}")

    def run_sequence(self):
        steps = [("U-ONE", "good"),
                 ("U-TWO-BAD", "field"),
                 ("U-TWO", "good"),
                 ("U-THREE-BADIP", "good"),   # ip corruption flagged below
                 ("U-THREE", "good"),
                 ("U-FOUR-ZERO", "zero"),
                 ("U-FIVE-BADP", "payload"),
                 ("U-FIVE", "good")]
        time.sleep(1.0)
        for text, mode in steps:
            if self.stop:
                return
            if text == "U-THREE-BADIP":
                payload = text.encode()
                seg = struct.pack(">HHHH", 9091, 9090, 8 + len(payload), 0) + payload
                pseudo = ipb(PEER_IP) + ipb(GUEST_IP) + struct.pack(">BBH", 0, 17, len(seg))
                c = cksum(pseudo + seg)
                if c == 0:
                    c = 0xFFFF
                seg = seg[:6] + struct.pack(">H", c) + seg[8:]
                self.send_ip(GUEST_IP, 17, seg, corrupt_ip=True)
                self.log("udp sent 'U-THREE-BADIP' mode=badip")
            else:
                self.udp_dgram(text, mode)
            time.sleep(1.5)
        self.seq_done = True
        self.log("sequence done")

    # ---- handlers ----
    def on_arp(self, f):
        if len(f) < 42:
            return
        op = struct.unpack(">H", f[20:22])[0]
        tip = socket.inet_ntoa(f[38:42])
        if op == 1 and tip == PEER_IP:
            rep = struct.pack(">HHBBH", 1, 0x0800, 6, 4, 2)
            rep += PEER_MAC + ipb(PEER_IP) + f[22:28] + f[28:32]
            self.send_frame(f[6:12], 0x0806, rep)
            self.log("arp replied")

    def on_dhcp(self, body, xid, chaddr):
        mtype = None
        o = 240
        while o + 1 < len(body):
            t = body[o]
            if t == 0:
                o += 1
                continue
            if t == 255:
                break
            l = body[o + 1]
            if t == 53:
                mtype = body[o + 2]
            o += 2 + l
        if mtype not in (1, 3):
            return
        rtype = 2 if mtype == 1 else 5
        b = bytearray(300)
        b[0] = 2; b[1] = 1; b[2] = 6
        struct.pack_into(">I", b, 4, xid)
        b[10:12] = b"\x80\x00"
        b[16:20] = ipb(GUEST_IP)
        b[20:24] = ipb(PEER_IP)
        b[28:34] = chaddr
        struct.pack_into(">I", b, 236, 0x63825363)
        opts = bytes([53, 1, rtype,
                      54, 4]) + ipb(PEER_IP) + bytes([
                      51, 4, 0, 0, 0x0E, 0x10,
                      1, 4, 255, 255, 255, 0,
                      3, 4]) + ipb(PEER_IP) + bytes([6, 4]) + ipb(PEER_IP) + bytes([255])
        b[240:240 + len(opts)] = opts
        udp = struct.pack(">HHHH", 67, 68, 8 + 300, 0) + bytes(b)
        self.send_ip("255.255.255.255", 17, udp, dst_mac=BCAST_MAC)
        self.log(f"dhcp {'OFFER' if rtype == 2 else 'ACK'} sent")

    def _connect(self):
        t0 = time.time()
        while not self.stop and time.time() - t0 < 120:
            try:
                s = socket.create_connection(("127.0.0.1", 39002), timeout=5)
                s.settimeout(0.2)
                self.s = s
                self.log("transport connected")
                return True
            except OSError:
                time.sleep(0.5)
        return False

    def _next_frame(self):
        while len(self.rbuf) < 4:
            chunk = self.s.recv(65536)
            if not chunk:
                raise OSError("eof")
            self.rbuf += chunk
        n = struct.unpack(">I", self.rbuf[:4])[0]
        while len(self.rbuf) < 4 + n:
            chunk = self.s.recv(65536)
            if not chunk:
                raise OSError("eof")
            self.rbuf += chunk
        f = self.rbuf[4:4 + n]
        self.rbuf = self.rbuf[4 + n:]
        return f

    def run(self):
        if not self._connect():
            return
        while not self.stop:
            try:
                f = self._next_frame()
            except socket.timeout:
                continue
            except OSError:
                break
            if len(f) < 14:
                continue
            if self.guest_mac is None:
                self.guest_mac = f[6:12]
            et = struct.unpack(">H", f[12:14])[0]
            if et == 0x0806:
                self.on_arp(f)
            elif et == 0x0800:
                p = f[14:]
                if len(p) < 20:
                    continue
                ihl = (p[0] & 0xF) * 4
                proto = p[9]
                body = p[ihl:]
                if proto == 17 and len(body) >= 8:
                    sp, dp = struct.unpack(">HH", body[:4])
                    if dp == 67:
                        bootp = body[8:]
                        if len(bootp) >= 240:
                            xid = struct.unpack(">I", bootp[4:8])[0]
                            self.on_dhcp(bootp, xid, bootp[28:34])
                    elif dp == 9091 and body[8:13] == b"READY" and not self.seq_started:
                        self.seq_started = True
                        self.log("READY received, starting sequence")
                        threading.Thread(target=self.run_sequence, daemon=True).start()


class HMP:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(50):
            try:
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.2)
        else:
            raise RuntimeError("cannot connect to monitor")
        self.s.settimeout(2)
        self._drain()

    def _drain(self):
        try:
            while self.s.recv(65536):
                pass
        except OSError:
            pass

    def cmd(self, line):
        self.s.sendall(line.encode() + b"\n")
        time.sleep(0.4)
        self._drain()

    def close(self):
        try:
            self.s.sendall(b"quit\n")
        except OSError:
            pass
        self.s.close()


def type_text(hmp, text):
    for ch in text:
        if ch == "\n":
            hmp.cmd("sendkey ret")
        elif ch == " ":
            hmp.cmd("sendkey spc")
        elif ch == "/":
            hmp.cmd("sendkey slash")
        else:
            hmp.cmd(f"sendkey {ch}")
        time.sleep(0.12)


def boot():
    log = f"{TMP}/serial.log"
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"])
    r = subprocess.run([sys.executable, os.path.join(HERE, "make_ext2_root.py"),
                        "--out", f"{TMP}/ext2.raw", "--size-mb", "1024"])
    if r.returncode != 0:
        raise RuntimeError("ext2 disk build failed")
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-smp", "4",
            "-cpu", "max", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2.raw",
            "-device", "nvme,serial=LONGOSO224,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0",
            "-netdev", "socket,id=n0,listen=127.0.0.1:39002",
            "-display", "none", "-vga", "std", "-serial", f"file:{log}",
            "-monitor", f"unix:{TMP}/mon.sock,server=on,wait=off", "-no-reboot"]
    p = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                         stderr=open(f"{TMP}/qemu.stderr.log", "wb"))

    def serial():
        try:
            with open(log, "rb") as fh:
                return fh.read().decode(errors="replace")
        except OSError:
            return ""
    return p, serial, f"{TMP}/mon.sock"


def wait_for(serial, needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial():
            return True
        time.sleep(0.5)
    return needle in serial()


def line_with(s, tag, needle):
    return any(tag in ln and needle in ln for ln in s.splitlines())


def main():
    total = 11
    peer = Peer()
    th = threading.Thread(target=peer.run, daemon=True)
    th.start()
    p, serial, sock = boot()
    try:
        check("READY", wait_for(serial, "[NVMe STORAGE] READY", 480))
        t0 = time.time()
        while time.time() - t0 < 60 and not any("dhcp ACK" in e for e in peer.events):
            time.sleep(0.5)
        time.sleep(3)
        hmp = HMP(sock)
        type_text(hmp, "lxrun /p224\n")
        done = wait_for(serial, "P224 DONE", 420)
        s = serial()
        check("WIRE_SEQ", done and all(f"P224 {n} PASS" in s for n in
              ("RECV_ONE", "RECV_TWO", "RECV_THREE", "RECV_ZERO", "RECV_FIVE")))
        check("DROP_UDP_FIELD", line_with(s, "[UDP] BADCKSUM", "n=00000001"))
        check("DROP_IP", line_with(s, "[IP] BADCKSUM", "n=00000001"))
        check("DROP_UDP_PAYLOAD", line_with(s, "[UDP] BADCKSUM", "n=00000002"))
        check("LOOP_OK", "P224 LOOP PASS" in s)
        type_text(hmp, "tcpcksum\n")
        ok = wait_for(serial, "[UDP] badcksum=00000002", 30)
        s = serial()
        check("IP_COUNT_FINAL", ok and "[IP] badcksum=00000001" in s)
        check("UDP_COUNT_FINAL", "[UDP] badcksum=00000002" in s)
        check("TCP_COUNT_ZERO", "[TCP] badcksum=00000000" in s)
        check("PEER_DONE", peer.seq_done)
        check("HALT0", not re.search(r"halting|\[FAULT\]|PANIC|park-offstack|bad-faddr", s))
        hmp.close()
    finally:
        peer.stop = True
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    npass = sum(1 for _, ok in CHECKS if ok)
    print(f"RESULT: {npass}/{total} PASS", flush=True)
    print("LOGS:", TMP, flush=True)


if __name__ == "__main__":
    main()
