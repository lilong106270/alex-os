#!/usr/bin/env python3
"""o225 acceptance: LX TCP recv timeout-vs-EOF semantics (o222 hang).

QEMU slirp cannot be scripted, so -- as in o222 -- this harness
uses `-netdev socket` (TCP listen mode, length-prefixed frames)
with a Python crafted-frame peer that is the guest's whole network:
DHCP server, ARP responder and a TCP peer at 10.9.9.1:8080 that
runs three sequential connections:

  A (first connect):  SYN-ACK, then silence for 5 s, then
      "LATE-DATA\\n", then FIN once the guest ACKs it. The probe's
      blocking recv must return the 10 bytes with elapsed >= 4 s
      (the old code returned 0 at ~3 s -- a fake EOF), and the
      next recv must return 0 (true EOF).
  B (second connect): SYN-ACK, silence; the probe sets SO_RCVTIMEO
      to 1 s, so recv must return -1/EAGAIN after ~1 s; getsockopt
      must read 1 s back; after clearing the timeout the peer sends
      "FAST\\n" (timeout did not kill the connection), then FINs
      and the next recv must return 0.
  C (third connect):  SYN-ACK, silence; the probe sets O_NONBLOCK
      and recv must return -1/EAGAIN immediately (never 0).

Checks are the probe's own P225 verdict lines on serial, so a
timeout/EOF mix-up fails the exact assertions in probe225.
"""
import os, re, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o225-",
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
    def __init__(self):
        self.s = None
        self.rbuf = b""
        self.guest_mac = None
        self.stop = False
        self.lock = threading.Lock()
        self.ip_id = 1
        self.events = []
        # conns keyed by guest source port:
        # {base, state, established_at, sent_late, sent_fast, kind}
        self.conns = {}
        self.done_a = False
        self.done_b = False
        self.t_arm = None
        self.t_late = None

    def log(self, msg):
        with self.lock:
            self.events.append(msg)
        print("[peer]", msg, flush=True)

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

    def tcp_seg(self, guest_port, flags, seq, ack, payload=b""):
        hdr = struct.pack(">HHIIBBHHH", 8080, guest_port, seq, ack,
                          5 << 4, flags, 8192, 0, 0)
        seg = hdr + payload
        pseudo = ipb(PEER_IP) + ipb(GUEST_IP) + struct.pack(">BBH", 0, 6, len(seg))
        c = cksum(pseudo + seg)
        seg = seg[:16] + struct.pack(">H", c) + seg[18:]
        self.send_ip(GUEST_IP, 6, seg)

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
        plen = len(seg) - hlen
        self.log(f"guest seg sport={sport} flags={flags:02x} seq={seq} ack={ack} plen={plen}" + (f" pay={seg[hlen:].hex()}" if plen else ""))
        SYN, ACK, FIN = 0x02, 0x10, 0x01
        c = self.conns.get(sport)
        if flags & SYN and c is None:
            kind = "ABC"[len(self.conns)] if len(self.conns) < 3 else "?"
            base = 1000 * (len(self.conns) + 1)
            self.conns[sport] = {"base": base, "state": 1, "kind": kind,
                                 "est": None, "sent_late": False, "sent_fast": False,
                                 "gack": seq + 1, "nseq": base + 1}
            self.tcp_seg(sport, SYN | ACK, base, seq + 1)
            self.log(f"conn {kind} syn-ack sent base={base}")
            return
        if c is None:
            return
        # track the guest's next expected sequence: our ACK field
        if seq + plen > c["gack"]:
            c["gack"] = seq + plen
        if plen > 0:
            # ACK guest data at once (stops retransmission) and, for
            # A, start the 5 s silence window at ARM receipt; for B,
            # "GO" triggers FAST at once (event-driven, no clock race).
            self.tcp_seg(sport, ACK, c["nseq"], c["gack"])
            if c["kind"] == "A" and self.t_arm is None:
                self.t_arm = time.time()
                self.log("conn A ARM received, silence window starts")
            if c["kind"] == "B" and not c["sent_fast"] and seg[hlen:] == b"GO":
                self.tcp_seg(sport, 0x18, 2001, c["gack"], b"FAST\n")
                c["sent_fast"] = True
                c["nseq"] = 2006
                self.log("conn B FAST sent (on GO)")
        if flags & SYN:
            # retransmitted SYN: resend SYN-ACK
            self.tcp_seg(sport, SYN | ACK, c["base"], seq + 1)
            return
        if c["state"] == 1 and (flags & ACK) and ack == c["base"] + 1:
            c["state"] = 2
            c["est"] = time.time()
            self.log(f"conn {c['kind']} established")
            return
        if c["kind"] == "A" and c["state"] == 2 and (flags & ACK) and ack == 1011:
            self.tcp_seg(sport, FIN | ACK, 1011, c["gack"])
            c["nseq"] = 1012
            c["state"] = 3
            self.done_a = True
            self.log("conn A fin sent")
        elif c["kind"] == "B" and c["state"] == 2 and (flags & ACK) and ack == 2006:
            self.tcp_seg(sport, FIN | ACK, 2006, c["gack"])
            c["nseq"] = 2007
            c["state"] = 3
            self.done_b = True
            self.log("conn B fin sent")

    def _advance_timed(self):
        now = time.time()
        for sport, c in list(self.conns.items()):
            if c["state"] != 2 or c["est"] is None:
                continue
            if c["kind"] == "A" and not c["sent_late"] and self.t_arm is not None and now >= self.t_arm + 5.0:
                self.tcp_seg(sport, 0x18, 1001, c["gack"], b"LATE-DATA\n")
                c["sent_late"] = True
                c["nseq"] = 1011
                self.t_late = now
                self.log("conn A LATE-DATA sent")

    def _connect(self):
        t0 = time.time()
        while not self.stop and time.time() - t0 < 120:
            try:
                s = socket.create_connection(("127.0.0.1", 39003), timeout=5)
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
                # Ethernet frames are padded to 60 bytes: delimit by
                # the IP total-length field, or plen/gack pick up pad
                # bytes and the guest drops our ACKs as beyond snd_nxt.
                tot = struct.unpack(">H", p[2:4])[0]
                if 20 <= tot <= len(p):
                    p = p[:tot]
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
                    if struct.unpack(">H", body[2:4])[0] == 8080:
                        self.on_tcp(body)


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
            "-device", "nvme,serial=LONGOSO225,id=nv0",
            "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
            "-device", "rtl8139,netdev=n0",
            "-netdev", "socket,id=n0,listen=127.0.0.1:39003",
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
        type_text(hmp, "lxrun /p225\n")
        done = wait_for(serial, "P225 DONE", 300)
        s = serial()
        check("A1_SILENT", done and "P225 A1_SILENT PASS" in s)
        check("A1_HOST_DELAY", peer.t_arm is not None and peer.t_late is not None
              and peer.t_late - peer.t_arm >= 4.5)
        check("A2_EOF", "P225 A2_EOF PASS" in s)
        check("B1_RCVTIMEO", "P225 B1_RCVTIMEO PASS" in s)
        check("B2_GETOPT", "P225 B2_GETOPT PASS" in s)
        check("B3_FAST", "P225 B3_FAST PASS" in s)
        check("B4_EOF", "P225 B4_EOF PASS" in s)
        check("C1_NB", "P225 C1_NB PASS" in s)
        check("PEER_DONE", peer.done_a and peer.done_b)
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
