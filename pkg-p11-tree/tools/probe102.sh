#!/usr/bin/bash
# o93 probe: named AF_UNIX sockets - stream + datagram + node semantics.
export HOME=/tmp
python3 - <<'PYEOF'
import socket, os, stat, errno

def ok(n):
    print("UX-" + n, flush=True)

S = "/tmp/ux-s.sock"; D = "/tmp/ux-d.sock"
for p in (S, D):
    try: os.unlink(p)
    except OSError: pass

# --- stream ---
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(S); srv.listen(4)
try:
    s2 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s2.bind(S)
    print("UX-NO-ADDRINUSE", flush=True)
except OSError as e:
    if e.errno == errno.EADDRINUSE: ok("ADDRINUSE-OK")
st = os.stat(S)
if stat.S_ISSOCK(st.st_mode): ok("STAT-SOCK-OK")
try:
    open(S, "r"); print("UX-NO-ENXIO", flush=True)
except OSError as e:
    if e.errno == errno.ENXIO: ok("ENXIO-OK")
if srv.getsockname() == S: ok("GETSOCKNAME-OK")
pid = os.fork()
if pid == 0:
    c = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c.connect(S)
    c.sendall(b"PING")
    data = c.recv(16)
    if data == b"PONG": ok("STREAM-PONG-OK")
    if c.getpeername() == S: ok("GETPEERNAME-OK")
    c.sendmsg([b"MSG1"])
    data = c.recv(16)
    if data == b"MSG1": ok("SENDMSG-OK")
    c.shutdown(socket.SHUT_WR)
    os._exit(0)
conn, addr = srv.accept()
data = conn.recv(16)
if data == b"PING": ok("STREAM-PING-OK")
conn.sendall(b"PONG")
data = conn.recv(16)
if data == b"MSG1":
    conn.sendall(b"MSG1")
    ok("ACCEPT-RECVMSG-OK")
eof = conn.recv(16)
if eof == b"": ok("SHUTDOWN-EOF-OK")
os.waitpid(pid, 0)
conn.close(); srv.close()
os.unlink(S)
s3 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s3.bind(S); s3.close(); os.unlink(S)
ok("REBIND-OK")

# --- datagram ---
ds = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
ds.bind(D)
pid = os.fork()
if pid == 0:
    c = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    c.sendto(b"DG1", D)
    c.connect(D)
    c.send(b"DG2")
    os._exit(0)
data, addr = ds.recvfrom(64)
if data == b"DG1": ok("DGRAM-1-OK")
data, addr = ds.recvfrom(64)
if data == b"DG2": ok("DGRAM-2-OK")
os.waitpid(pid, 0)
ds.close(); os.unlink(D)
print("UX-DONE", flush=True)
PYEOF
