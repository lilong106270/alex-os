#!/usr/bin/bash
echo == postinst-probe
rm -rf /troot2
mkdir -p /troot2/bin /troot2/lib64 /troot2/lib/x86_64-linux-gnu /troot2/var/lib/dpkg/info /troot2/var/lib/dpkg/triggers /troot2/var/lib/dpkg/updates
cp /usr/bin/bash /troot2/bin/sh
cp /lib64/ld-linux-x86-64.so.2 /troot2/lib64/
for L in libc.so.6 libtinfo.so.6 libselinux.so.1 libpcre2-8.so.0; do cp /lib/x86_64-linux-gnu/$L /troot2/lib/x86_64-linux-gnu/; done
touch /troot2/var/lib/dpkg/status
/usr/bin/dpkg --root=/troot2 -i /pkgs/alex-hello2_1.0_amd64.deb
echo DPKGI2 rc=$?
cat /troot2/usr/share/alex-hello/postinst-ran
grep "Status:" /troot2/var/lib/dpkg/status
ls /usr/share/alex-hello/postinst-ran
echo OUTER-CHECK rc=$?
echo PROBE6-DONE
