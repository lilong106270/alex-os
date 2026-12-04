#!/usr/bin/bash
# o94 probe: netlink NETLINK_ROUTE read path - link/addr/route dumps,
# error replies, MSG_PEEK, single-object get, EAGAIN on an empty queue.
export HOME=/tmp
python3 - <<'PYEOF'
import socket, struct

def ok(n):
    print("NL-" + n, flush=True)

def read_msgs(s):
    msgs = []
    while True:
        data = s.recv(65535)
        off = 0
        while off + 16 <= len(data):
            ln, ty, fl, sq, pd = struct.unpack_from("IHHII", data, off)
            msgs.append((ln, ty, fl, sq, data[off:off+ln]))
            if ty == 3:
                return msgs
            if ln <= 0:
                return msgs
            off += (ln + 3) & ~3

def send_req(s, rtype, seq, dump=True, index=0):
    body = struct.pack("BxHiII", 0, 0, index, 0, 0)
    flags = 1 | (0x300 if dump else 0)
    s.send(struct.pack("IHHII", 32, rtype, flags, seq, 0) + body)

def attrs(msg, start):
    out = {}
    ln = struct.unpack_from("I", msg, 0)[0]
    off = start
    while off + 4 <= ln:
        alen, atype = struct.unpack_from("HH", msg, off)
        if alen < 4:
            break
        out[atype] = msg[off+4:off+alen]
        off += (alen + 3) & ~3
    return out

s = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, 0)
ok("SOCK-OK")
s.bind((0, 0))
ok("BIND-OK")
name = s.getsockname()
if name[0] != 0:
    ok("GETSOCKNAME-OK")

# --- GETLINK dump (plain send) ---
send_req(s, 18, 4242)
msgs = read_msgs(s)
links = {}
seq_ok = True
for ln, ty, fl, sq, raw in msgs:
    if sq != 4242:
        seq_ok = False
    if ty != 16:
        continue
    fam, typ, idx, iflags, change = struct.unpack_from("BxHiII", raw, 16)
    a = attrs(raw, 32)
    nm = a.get(3, b"").rstrip(b"\x00").decode()
    mtu = struct.unpack("I", a[4])[0] if 4 in a else -1
    links[idx] = (nm, mtu, iflags)
if links.get(1, ("", 0, 0))[0] == "lo" and links.get(1, ("", 0, 0))[1] == 65536 \
   and links.get(2, ("", 0, 0))[0] == "eth0" and links.get(2, ("", 0, 0))[1] == 1500:
    ok("LINK-OK")
if seq_ok:
    ok("SEQ-OK")

# --- GETADDR dump via sendmsg ---
body = struct.pack("BxHiII", 0, 0, 0, 0, 0)
req = struct.pack("IHHII", 32, 22, 1 | 0x300, 77, 0) + body
n = s.sendmsg([req])
msgs = read_msgs(s)
addrs = {}
for ln, ty, fl, sq, raw in msgs:
    if ty != 20:
        continue
    fam, plen, iflags, scope, idx = struct.unpack_from("BBBBI", raw, 16)
    a = attrs(raw, 24)
    if 1 in a and len(a[1]) == 4:
        addrs[idx] = ".".join(str(b) for b in a[1])
if addrs.get(1) == "127.0.0.1" and addrs.get(2) == "10.0.2.15":
    ok("ADDR-OK")
if n == len(req):
    ok("SENDMSG-OK")

# --- GETROUTE dump, MSG_PEEK first ---
send_req(s, 26, 99)
peek = s.recv(4096, socket.MSG_PEEK)
msgs = read_msgs(s)
raw_all = b"".join(raw for ln, ty, fl, sq, raw in msgs)
if peek and raw_all[:len(peek)] == peek:
    ok("PEEK-OK")
gw_ok = False
net_ok = False
for ln, ty, fl, sq, raw in msgs:
    if ty != 24:
        continue
    fam, dlen, slen, tos, table, proto, scope, rtype = struct.unpack_from("BBBBBBBB", raw, 16)
    a = attrs(raw, 28)
    if dlen == 0 and 5 in a and ".".join(str(b) for b in a[5]) == "10.0.2.2":
        gw_ok = True
    if dlen == 24 and 1 in a and ".".join(str(b) for b in a[1]) == "10.0.2.0":
        net_ok = True
if gw_ok and net_ok:
    ok("ROUTE-OK")

# --- single GETLINK for eth0 (no DUMP flag) ---
send_req(s, 18, 55, dump=False, index=2)
data = s.recv(65535)
ln, ty, fl, sq, pd = struct.unpack_from("IHHII", data, 0)
if ty == 16:
    fam, typ, idx, iflags, change = struct.unpack_from("BxHiII", data, 16)
    a = attrs(data, 32)
    if idx == 2 and a.get(3, b"").rstrip(b"\x00") == b"eth0":
        ok("GETONE-OK")

# --- unsupported op -> NLMSG_ERROR -95 ---
body = struct.pack("BxHiII", 0, 0, 0, 0, 0)
s.send(struct.pack("IHHII", 32, 16, 1 | 4, 9, 0) + body)
data = s.recv(65535)
ln, ty, fl, sq, pd = struct.unpack_from("IHHII", data, 0)
err = struct.unpack_from("i", data, 16)[0] if ty == 2 else 0
if ty == 2 and err == -95:
    ok("ERROR-OK")

# --- empty queue, nonblocking -> EAGAIN ---
s2 = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, 0)
s2.setblocking(False)
try:
    s2.recv(4096)
    print("NL-NO-EAGAIN", flush=True)
except BlockingIOError:
    ok("EAGAIN-OK")

print("NL-DONE", flush=True)
PYEOF
