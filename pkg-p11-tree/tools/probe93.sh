#!/usr/bin/bash
PORT=${1:-18088}
/usr/bin/curl --version | head -1
/usr/bin/curl --version | grep -q "curl 8.5.0" && echo CURL-VERSION-OK
/usr/bin/openssl version
/usr/bin/openssl version | grep -q "OpenSSL 3.0" && echo OPENSSL-VERSION-OK
/usr/bin/curl -s http://10.0.2.2:$PORT/curltest.txt
/usr/bin/curl -s http://10.0.2.2:$PORT/curltest.txt | grep -q CURL-HTTP-42 && echo CURL-HTTP-OK
echo CURL-DONE
