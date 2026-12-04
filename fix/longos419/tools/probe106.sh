#!/usr/bin/bash
# o97 probe: daemon basics - double-fork + setsid + chdir + umask +
# fd redirect to /dev/null + pidfile + singleton + HUP/TERM handling,
# all driven by a Python controller that forks the daemon inline.
export HOME=/tmp
python3 - <<'PYEOF'
import os, signal, time
PIDF = "/tmp/dm97.pid"; STAT = "/tmp/dm97.stat"; HB = "/tmp/dm97.hb"
SINGLE = "/tmp/dm97.single"; MODEF = "/tmp/dm97.mode"
for f in (PIDF, STAT, HB, SINGLE, MODEF):
    try: os.unlink(f)
    except OSError: pass

def daemon_main():
    os.chdir("/")
    os.umask(0)
    fd = os.open("/dev/null", os.O_RDWR)
    os.dup2(fd, 0); os.dup2(fd, 1); os.dup2(fd, 2)
    if fd > 2: os.close(fd)
    os.write(1, b"DM-LEAK\n")  # must NOT reach the serial log
    term = []
    def on_term(s, f): term.append(1)
    def on_hup(s, f): pass
    signal.signal(signal.SIGTERM, on_term)
    signal.signal(signal.SIGHUP, on_hup)
    mfd = os.open(MODEF, os.O_CREAT | os.O_WRONLY, 0o666)
    os.close(mfd)
    with open(PIDF, "w") as f: f.write(str(os.getpid()))
    with open(STAT, "w") as f:
        f.write("pid=%d sid=%d pgid=%d ppid=%d cwd=%s\n" % (
            os.getpid(), os.getsid(0), os.getpgrp(), os.getppid(), os.getcwd()))
    n = 0
    while not term:
        with open(HB, "a") as f: f.write("beat %d\n" % n)
        n += 1
        time.sleep(0.5)
    with open(STAT, "a") as f: f.write("TERM\n")
    os._exit(0)

def spawn(single_check=False):
    c1 = os.fork()
    if c1 == 0:
        os.setsid()
        c2 = os.fork()
        if c2 > 0:
            os._exit(0)
        if single_check:
            try:
                with open(PIDF) as f: opid = int(f.read().strip())
                os.kill(opid, 0)
                with open(SINGLE, "w") as f: f.write("singleton\n")
            except Exception:
                pass
            os._exit(0)
        daemon_main()
        os._exit(0)
    return c1

def hbsize():
    try: return os.path.getsize(HB)
    except OSError: return 0

c1 = spawn()
os.waitpid(c1, 0)
time.sleep(0.4)
with open(PIDF) as f: dpid = int(f.read().strip())
st = {}
with open(STAT) as f:
    for kv in f.read().split():
        k, v = kv.split("=", 1)
        st[k] = v
if st["sid"] == st["pgid"] and st["sid"] != "0":
    print("DM-SESSION", flush=True)
if st["ppid"] == "1":  # r1 disk forensics: guest reparents to 1, same as host
    print("DM-PPID", flush=True)
if st["cwd"] == "/":
    print("DM-CWD", flush=True)
if (os.stat(MODEF).st_mode & 0o777) == 0o666:
    print("DM-UMASK", flush=True)
s0 = hbsize()
time.sleep(1.2)
if hbsize() > s0:
    print("DM-HB", flush=True)
c1b = spawn(single_check=True)
os.waitpid(c1b, 0)
time.sleep(0.5)  # r1 race: waitpid reaps the intermediate, not the marker-writing grandchild
try:
    os.kill(dpid, 0)
    alive = True
except OSError:
    alive = False
if os.path.exists(SINGLE) and alive:
    print("DM-SINGLETON", flush=True)
s1 = hbsize()
os.kill(dpid, signal.SIGHUP)
time.sleep(1.0)
if hbsize() > s1:
    print("DM-HUP", flush=True)
s2 = hbsize()
os.kill(dpid, signal.SIGTERM)
time.sleep(1.0)
# r1 lesson: kill(pid, 0) succeeds on a zombie (Linux semantics too) and the
# guest's orphan reaper runs on shell polls, so "dead" is observed as
# heartbeat stopped + TERM marker, not via kill-0.
with open(STAT) as f: termok = "TERM" in f.read()
if hbsize() == s2 and termok:
    print("DM-TERM", flush=True)
PYEOF
echo DM-DONE
