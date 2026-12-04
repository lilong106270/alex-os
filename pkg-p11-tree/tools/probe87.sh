#!/usr/bin/bash
echo == apt-probe
rm -rf /troot3
mkdir -p /troot3/bin /troot3/lib64 /troot3/lib/x86_64-linux-gnu /troot3/etc/apt /troot3/etc/apt/apt.conf.d /troot3/etc/apt/preferences.d /troot3/var/lib/dpkg/info /troot3/var/lib/dpkg/triggers /troot3/var/lib/dpkg/updates /troot3/var/lib/apt/lists/partial /troot3/var/cache/apt/archives/partial /troot3/var/log/apt
cp /usr/bin/bash /troot3/bin/sh
cp /lib64/ld-linux-x86-64.so.2 /troot3/lib64/
for L in libc.so.6 libtinfo.so.6 libselinux.so.1 libpcre2-8.so.0; do cp /lib/x86_64-linux-gnu/$L /troot3/lib/x86_64-linux-gnu/; done
touch /troot3/var/lib/dpkg/status
echo 'deb [trusted=yes] file:///repo ./' > /troot3/etc/apt/sources.list
/usr/bin/apt-get -o Dir=/troot3 update
echo APTUPD rc=$?
/usr/bin/apt-get -o Dir=/troot3 -o Dpkg::Use-Pty=false install -y alex-hello2
echo APTINS rc=$?
# o84 fix: apt's Dir= only redirects apt's own directories; dpkg (no
# --root/--admindir passed) installs into the system root, so the
# postinst marker and status live outside /troot3, not inside it.
cat /usr/share/alex-hello/postinst-ran
grep "Status:" /var/lib/dpkg/status
echo PROBE7-DONE
