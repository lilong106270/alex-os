# o81 diagnostic probe: run the failing smoke snippets with output visible.
echo "== mkdir-p"
rm -rf /wsmoke
mkdir -p /wsmoke/sub/deep
echo "MKDIRP rc=$?"
ls -ld /wsmoke /wsmoke/sub /wsmoke/sub/deep
echo "== pipe-tr"
seq 1 5 | tr '\n' ' '
echo "PIPELINE rc=$?"
x=$(seq 1 5 | tr '\n' ' ')
echo "PTR=[$x]"
echo "== cp-cmp"
cp /hello.txt /wsmoke/c1
echo "CP rc=$?"
cmp /hello.txt /wsmoke/c1
echo "CMP rc=$?"
echo "== sed-subst"
echo foo > /wsmoke/s1
sed -i s/foo/bar/ /wsmoke/s1
echo "SED rc=$?"
cat /wsmoke/s1
echo "== uniq-count"
printf 'x\nx\ny\n' | sort | uniq -c
echo "UNIQ rc=$?"
printf 'x\nx\ny\n' | sort | uniq -c | grep '2 x'
echo "UNIQGREP rc=$?"
echo "== find-count"
touch /wsmoke/sub/a.txt /wsmoke/sub/b.txt /wsmoke/sub/deep/c.txt
echo "TOUCH rc=$?"
find /wsmoke/sub -name '*.txt'
echo "FIND rc=$?"
find /wsmoke/sub -name '*.txt' | wc -l
echo "== tar-roundtrip"
mkdir -p /wsmoke/tree
echo TDATA > /wsmoke/tree/f.txt
tar -cf /wsmoke/t.tar -C /wsmoke tree
echo "TARCF rc=$?"
mkdir /wsmoke/out
tar -xf /wsmoke/t.tar -C /wsmoke/out
echo "TARXF rc=$?"
cmp /wsmoke/tree/f.txt /wsmoke/out/tree/f.txt
echo "TARCMP rc=$?"
echo "== gzip-roundtrip"
cp /lib/x86_64-linux-gnu/libc.so.6 /wsmoke/big
gzip -c /wsmoke/big > /wsmoke/big.gz
echo "GZ rc=$?"
gzip -dc /wsmoke/big.gz | cmp - /wsmoke/big
echo "GZCMP rc=$?"
echo "== xargs-basic"
printf 'a b' | xargs -n1 echo
echo "XARGS rc=$?"
printf 'a b' | xargs -n1 echo | wc -l
echo "== mktemp-file"
f=$(mktemp)
echo "MKTEMP rc=$? f=[$f]"
echo zz > $f
grep -q zz $f
echo "MKGREP rc=$?"
rm $f
echo "PROBE-DONE"
