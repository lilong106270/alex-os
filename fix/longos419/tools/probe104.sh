#!/usr/bin/bash
# o95 probe: syslog via /dev/log kernel sink - python syslog module,
# raw datagram, and a glibc C program; all messages must land in
# /var/log/syslog, and /dev/log must exist as a socket node.
export HOME=/tmp
rm -f /var/log/syslog
python3 - <<'PYEOF'
import socket, syslog
syslog.openlog("o95py", syslog.LOG_PID, syslog.LOG_DAEMON)
syslog.syslog(syslog.LOG_INFO, "py-hello-95")
syslog.syslog(syslog.LOG_AUTHPRIV | syslog.LOG_ERR, "py-auth-95")
syslog.closelog()
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
s.connect("/dev/log")
s.send(b"<13>raw-95-direct")
s.close()
print("SL-PY-SENT", flush=True)
PYEOF
cat > /tmp/sl95.c <<'CEOF'
#include <syslog.h>
int main(void){
  openlog("o95c", LOG_PID|LOG_NDELAY, LOG_USER);
  syslog(LOG_INFO, "c-hello-95");
  closelog();
  return 0;
}
CEOF
gcc /tmp/sl95.c -o /tmp/sl95 && /tmp/sl95 && echo SL-C-RAN
grep -q "o95py.*py-hello-95" /var/log/syslog && echo SL-PY
grep -q "<83>.*py-auth-95" /var/log/syslog && echo SL-PRI
grep -q "raw-95-direct" /var/log/syslog && echo SL-RAW
grep -q "o95c\[.*c-hello-95" /var/log/syslog && echo SL-C
test -S /dev/log && echo SL-NODE
echo SL-DONE
