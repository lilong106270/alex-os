#!/usr/bin/bash
echo == apt-worker-probe
rm -rf /troot3
mkdir -p /troot3/bin /troot3/lib64 /troot3/lib/x86_64-linux-gnu /troot3/etc/apt /troot3/etc/apt/apt.conf.d /troot3/var/lib/dpkg/info /troot3/var/lib/dpkg/triggers /troot3/var/lib/dpkg/updates /troot3/var/lib/apt/lists/partial /troot3/var/cache/apt/archives/partial
cp /usr/bin/bash /troot3/bin/sh
cp /lib64/ld-linux-x86-64.so.2 /troot3/lib64/
for L in libc.so.6 libtinfo.so.6 libselinux.so.1 libpcre2-8.so.0; do cp /lib/x86_64-linux-gnu/$L /troot3/lib/x86_64-linux-gnu/; done
touch /troot3/var/lib/dpkg/status
echo 'deb [trusted=yes] file:///repo ./' > /troot3/etc/apt/sources.list
/usr/bin/apt-get -o Dir=/troot3 -o Debug::pkgAcquire::Worker=1 update
echo APTUPD rc=$?
echo PROBE8-DONE
