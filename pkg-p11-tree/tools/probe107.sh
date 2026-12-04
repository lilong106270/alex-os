#!/usr/bin/bash
# o98 probe: nginx service pilot - config test, daemon start, HTTP 200,
# 404, HUP reload, QUIT shutdown, all against the guest curl client.
export HOME=/tmp
mkdir -p /tmp/ngx/logs /tmp/ngx/client_body_temp
/usr/bin/nginx -c /etc/nginx.conf -p /tmp/ngx/ -t > /tmp/ngx/t.out 2>&1
if grep -q "test is successful" /tmp/ngx/t.out; then echo NG-CONF; fi
/usr/bin/nginx -c /etc/nginx.conf -p /tmp/ngx/
python3 -c "import time; time.sleep(2)"
if [ -f /tmp/ngx/nginx.pid ] && kill -0 $(cat /tmp/ngx/nginx.pid) 2>/dev/null; then echo NG-START; fi
BODY=$(curl -s -m 10 http://127.0.0.1:8080/index.html)
if [ "$BODY" = "NGINX-PILOT-OK" ]; then echo NG-HTTP; fi
CODE=$(curl -s -m 10 -o /dev/null -w "%{http_code}" http://127.0.0.1:8080/nope.html)
if [ "$CODE" = "404" ]; then echo NG-404; fi
/usr/bin/nginx -c /etc/nginx.conf -p /tmp/ngx/ -s reload
python3 -c "import time; time.sleep(1)"
BODY=$(curl -s -m 10 http://127.0.0.1:8080/index.html)
if [ "$BODY" = "NGINX-PILOT-OK" ]; then echo NG-HUP; fi
/usr/bin/nginx -c /etc/nginx.conf -p /tmp/ngx/ -s quit
python3 -c "import time; time.sleep(1)"
if [ ! -f /tmp/ngx/nginx.pid ]; then
  if curl -s -m 5 http://127.0.0.1:8080/index.html >/dev/null 2>&1; then
    echo NG-QUIT-FAIL
  else
    echo NG-QUIT
  fi
fi
echo NG-DONE
