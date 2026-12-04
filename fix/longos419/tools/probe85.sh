#!/usr/bin/bash
echo == dpkg-probe3
rm -rf /troot /tx
mkdir -p /tx /troot/var/lib/dpkg/info
/usr/bin/dpkg-deb -x /pkgs/alex-hello_1.0_amd64.deb /tx
echo DEBX rc=$?
cat /tx/usr/share/alex-hello/hello.txt
ls -ln /tx/usr/share/alex-hello/
mkdir -p /troot/var/lib/dpkg/triggers
touch /troot/var/lib/dpkg/triggers/Lock
echo TOUCH rc=$?
rm /troot/var/lib/dpkg/triggers/Lock
/usr/bin/dpkg --root=/troot -i /pkgs/alex-hello_1.0_amd64.deb
echo DPKGI rc=$?
cat /troot/usr/share/alex-hello/hello.txt
grep "Status:" /troot/var/lib/dpkg/status
/usr/bin/dpkg-query --admindir=/troot/var/lib/dpkg -W -f='${Status} ${Version}\n' alex-hello
echo DPKGL rc=$?
echo PROBE5-DONE
