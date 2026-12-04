#!/usr/bin/env python3
"""o222 acceptance: receive-side TCP checksum verification.

QEMU slirp is a full TCP endpoint and cannot emit a bad-checksum
segment, so this harness replaces it with `-netdev socket` (UDP
length-prefixed TCP framing) and a Python crafted-frame peer that is the
guest's whole network: DHCP server, ARP responder and a hand-rolled
TCP server at 10.9.9.1:8080. The peer drives one connection:

  seg1 "GOOD-ONE\\n"   correct checksum          -> must arrive
  seg2 "GOOD-TWO\\n"   checksum field corrupted  -> must be dropped
                       (serial BADCKSUM n=1, no ACK advance on wire)
                       then retransmitted clean  -> must arrive
  seg3 "GOOD-THREE\\n" payload byte flipped AFTER the checksum was
                       computed (stale checksum) -> must be dropped
                       (BADCKSUM n=2), retransmitted clean -> arrives

Guest side is probe222 (/p222 via lxrun): exact-match reads prove
the byte stream never desynced (a leaked bad segment would corrupt
the stream and fail the matches), then a 127.0.0.1 self-connection
proves loopback delivery -- which passes through the same RX
verification with the sender's true pseudo-header -- is not
falsely dropped. Finally the shell `tcpcksum` command must report
badcksum=00000002 on serial.
"""
import os, re, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o222-",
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

class Peer:
    # Transport: QEMU socket netdev in TCP listen mode; frames carry
    # a 4-byte big-endian length prefix. (The UDP datagram mode is
    # unusable in this sandbox: host UDP sendto is EPERM even on
    # loopback -- verified 2026-11-27, o222 run1.)
    def __init__(self):
        self.s = None
        self.rbuf = b""
        self.guest_mac = None
        self.stop = False
        self.lock = threading.Lock()
        # TCP server state
        self.state = 0
        self.guest_port = None
        self.peer_seq = 1001          # next seq to send (ISS 1000 + SYN)
        self.bad_windows = []         # (t_start, ack_at_start)
        self.ack_advance_in_window = 0
        self.window_until = 0.0
        self.window_ack0 = None
        self.done = False
        self.ip_id = 1
        self.events = []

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

    def send_ip(self, dst_ip, proto, payload, dst_mac=None):
        hdr = struct.pack(">BBHHHBBH", 0x45, 0, 20 + len(payload),
                          self.ip_id, 0, 64, proto, 0) + ipb(PEER_IP) + ipb(dst_ip)
        self.ip_id += 1
        hdr = hdr[:10] + struct.pack(">H", cksum(hdr)) + hdr[12:]
        self.send_frame(dst_mac or self.guest_mac or BCAST_MAC, 0x0800, hdr + payload)

    def tcp_seg(self, flags, seq, ack, payload=b"", corrupt=None):
        hdr = struct.pack(">HHIIBBHHH", 8080, self.guest_port, seq, ack,
                          5 << 4, flags, 8192, 0, 0)
        seg = hdr + payload
        pseudo = ipb(PEER_IP) + ipb(GUEST_IP) + struct.pack(">BBH", 0, 6, len(seg))
        c = cksum(pseudo + seg)
        if corrupt == "field":
            c ^= 0xFFFF
        seg = seg[:16] + struct.pack(">H", c) + seg[18:]
        if corrupt == "payload":
            seg = seg[:20] + bytes([seg[20] ^ 0x01]) + seg[21:]
        self.send_ip(GUEST_IP, 6, seg)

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

    def on_tcp(self, seg):
        if len(seg) < 20:
            return
        sport, dport = struct.unpack(">HH", seg[:4])
        seq, ack = struct.unpack(">II", seg[4:12])
        hlen = (seg[12] >> 4) * 4
        flags = seg[13]
        self.log(f"guest seg flags={flags:02x} seq={seq} ack={ack} plen={len(seg) - hlen} state={self.state}")
        SYN, ACK, FIN = 0x02, 0x10, 0x01
        now = time.time()
        if now < self.window_until and ack != self.window_ack0:
            self.ack_advance_in_window += 1
            self.log(f"ACK ADVANCE IN BAD WINDOW: ack={ack} (was {self.window_ack0})")
        if flags & SYN and self.state == 0:
            self.guest_port = sport
            self.guest_iss = seq
            self.tcp_seg(SYN | ACK, 1000, seq + 1)
            self.state = 1
            self.log(f"syn-ack sent (guest iss={seq})")
            return
        if self.state == 1 and (flags & ACK) and ack == 1001:
            self.tcp_seg(0x18, 1001, seq, b"GOOD-ONE\n")   # PSH+ACK
            self.peer_seq = 1010
            self.state = 2
            self.log("seg1 good sent")
            return
        if self.state == 2 and (flags & ACK) and ack == 1010:
            self.tcp_seg(0x18, 1010, seq, b"GOOD-TWO\n", corrupt="field")
            self.window_until = now + 2.0
            self.window_ack0 = 1010
            self.state = 3
            self.log("seg2 BAD (field) sent, observing")
            return
        if self.state == 3 and now >= self.window_until:
            self.tcp_seg(0x18, 1010, seq, b"GOOD-TWO\n")
            self.state = 4
            self.log("seg2 clean retransmit sent")
            return
        if self.state == 4 and (flags & ACK) and ack == 1019:
            self.tcp_seg(0x18, 1019, seq, b"GOOD-THREE\n", corrupt="payload")
            self.window_until = now + 2.0
            self.window_ack0 = 1019
            self.state = 5
            self.log("seg3 BAD (payload) sent, observing")
            return
        if self.state == 5 and now >= self.window_until:
            self.tcp_seg(0x18, 1019, seq, b"GOOD-THREE\n")
            self.state = 6
            self.log("seg3 clean retransmit sent")
            return
        if self.state == 6 and (flags & ACK) and ack == 1030:
            self.tcp_seg(FIN | ACK, 1030, seq)
            self.state = 7
            self.done = True
            self.log("fin sent, peer done")

    def _connect(self):
        t0 = time.time()
        while not self.stop and time.time() - t0 < 120:
            try:
                s = socket.create_connection(("127.0.0.1", 39001), timeout=5)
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
                # let timed states advance even without guest traffic
                self._advance_timed()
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
                elif proto == 6:
                    sp = struct.unpack(">H", body[:2])[0]
                    if self.guest_port is None or sp == self.guest_port:
                        if struct.unpack(">H", body[2:4])[0] == 8080:
                            self.on_tcp(body)

    def _advance_timed(self):
        now = time.time()
        if self.state == 3 and now >= self.window_until:
            self.tcp_seg(0x18, 1010, self.guest_iss + 1, b"GOOD-TWO\n")
            self.state = 4
            self.log("seg2 clean retransmit sent (timer)")
        elif self.state == 5 and now >= self.window_until:
            self.tcp_seg(0x18, 1019, self.guest_iss + 1, b"GOOD-THREE\n")
            self.state = 6
            self.log("seg3 clean retransmit sent (timer)")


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
            "-device", "nvme,serial=LONGOSO222,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0",
            "-netdev", "socket,id=n0,listen=127.0.0.1:39001",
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


def main():
    total = 9
    peer = Peer()
    th = threading.Thread(target=peer.run, daemon=True)
    th.start()
    p, serial, sock = boot()
    try:
        check("READY", wait_for(serial, "[NVMe STORAGE] READY", 480))
        # let DHCP settle (peer ACKs), then run the probe
        t0 = time.time()
        while time.time() - t0 < 60 and not any("dhcp ACK" in e for e in peer.events):
            time.sleep(0.5)
        time.sleep(3)
        hmp = HMP(sock)
        type_text(hmp, "lxrun /p222\n")
        done = wait_for(serial, "P222 DONE", 300)
        s = serial()
        check("WIRE_OK", done and "P222 WIRE1 PASS" in s
              and "P222 WIRE2 PASS" in s and "P222 WIRE3 PASS" in s)
        check("DROP_FIELD", "[TCP] BADCKSUM" in s and "n=00000001" in s)
        check("DROP_PAYLOAD", "n=00000002" in s)
        check("NO_LEAK", peer.ack_advance_in_window == 0)
        check("LOOP_OK", "P222 LOOP_CONNECT PASS" in s
              and "P222 LOOP_RECV PASS" in s and "P222 LOOP_ECHO PASS" in s)
        check("PEER_DONE", peer.done)
        before = len(serial())
        type_text(hmp, "tcpcksum\n")
        ok = wait_for(serial, "[TCP] badcksum=00000002", 30)
        check("CKSUM_CMD", ok and len(serial()) > before)
        s = serial()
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
