# o81 probe round 2: find/stat/cp-big/sed with visible state after each step.
echo "== ls-sub"
rm -rf /wsmoke
mkdir -p /wsmoke/sub/deep
touch /wsmoke/sub/deep/c.txt
ls -la /wsmoke/sub
echo "== stat-deep"
stat /wsmoke/sub/deep
echo "STAT rc=$?"
stat -c %F /wsmoke/sub/deep
ls /wsmoke/sub/deep
echo "== find-sub"
find /wsmoke/sub
echo "FIND rc=$?"
echo "== cp-big"
cp /lib/x86_64-linux-gnu/libc.so.6 /wsmoke/big
echo "CP rc=$?"
ls -la /wsmoke
stat -c %s /wsmoke/big
echo "STATBIG rc=$?"
md5sum /wsmoke/big
echo "== sed-inplace"
echo foo > /wsmoke/s1
sed -i s/foo/bar/ /wsmoke/s1
echo "SED rc=$?"
cat /wsmoke/s1
echo "== tar-basic"
mkdir -p /wsmoke/tree
echo TDATA > /wsmoke/tree/f.txt
tar -cf /wsmoke/t.tar -C /wsmoke tree
echo "TARCF rc=$?"
ls -la /wsmoke
mkdir /wsmoke/out
tar -xf /wsmoke/t.tar -C /wsmoke/out
echo "TARXF rc=$?"
cat /wsmoke/out/tree/f.txt
echo "PROBE2-DONE"
