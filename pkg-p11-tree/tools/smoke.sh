# Alex OS P2 exit smoke corpus (o81): bash + coreutils on the ext2 root.
# Every case prints SMOKE-OK or SMOKE-FAIL; the footer reports the tally.
T=0; K=0
ok()  { K=$((K+1)); echo "SMOKE-OK $1"; }
bad() { echo "SMOKE-FAIL $1"; }
run() { T=$((T+1)); if eval "$2" >/dev/null 2>&1 </dev/null; then ok "$1"; else bad "$1"; fi }

W=/wsmoke
rm -rf $W; mkdir -p $W/sub/deep

run echo-builtin        'echo hello | grep -q hello'
run arith               'x=$((6*7)); [ $x -eq 42 ]'
run function            'f(){ local a=$1; echo $((a*2)); }; [ "$(f 21)" = 42 ]'
run for-loop            's=""; for i in 1 2 3; do s="$s$i"; done; [ "$s" = 123 ]'
run while-loop          'n=3; c=""; while [ $n -gt 0 ]; do c="${c}x"; n=$((n-1)); done; [ "$c" = xxx ]'
run if-elif             'v=2; if [ $v -eq 1 ]; then r=a; elif [ $v -eq 2 ]; then r=b; else r=c; fi; [ "$r" = b ]'
run case-stmt           'v=pat; case $v in pat) r=1;; *) r=0;; esac; [ $r -eq 1 ]'
run pipe-tr             '[ "$(seq 1 5 | tr "\n" " ")" = "1 2 3 4 5 " ]'
run cmdsubst            '[ "$(cat /hello.txt)" = "EXT2-HELLO-42" ]'
run redirect-append     'echo A > $W/t1; echo B >> $W/t1; [ "$(wc -l < $W/t1)" -eq 2 ]'
run heredoc             'cat > $W/hd <<EOF
line-one
EOF
grep -q line-one $W/hd'
run herestring          'grep -q hello <<< hello'
run file-tests          '[ -f /hello.txt ] && [ -d /usr ] && [ ! -e /nope ]'
run cp-cmp              'cp /hello.txt $W/c1 && cmp /hello.txt $W/c1'
run mv-basic            'cp /hello.txt $W/m1 && mv $W/m1 $W/m2 && [ -f $W/m2 ] && [ ! -e $W/m1 ]'
run hardlink            'ln /hello.txt $W/hl && [ "$(stat -c %h /hello.txt)" = 2 ]'
run symlink             'ln -s /hello.txt $W/sl && [ -L $W/sl ] && [ "$(readlink $W/sl)" = /hello.txt ] && grep -q EXT2 $W/sl'
run chmod-stat          'cp /hello.txt $W/ch && chmod 640 $W/ch && [ "$(stat -c %a $W/ch)" = 640 ]'
run grep-count          'printf "a\nb\na\n" > $W/g1; [ "$(grep -c a $W/g1)" = 2 ]'
run sed-subst           'echo foo > $W/s1; sed -i s/foo/bar/ $W/s1; grep -q bar $W/s1'
run sort-head-tail      'printf "3\n1\n2\n" > $W/n1; [ "$(sort -n $W/n1 | head -1)" = 1 ] && [ "$(sort -n $W/n1 | tail -1)" = 3 ]'
run uniq-count          'printf "x\nx\ny\n" | sort | uniq -c | grep -q "2 x"'
run cut-field           '[ "$(cut -d: -f1 /etc/passwd | head -1)" = root ]'
run find-count          'touch $W/sub/a.txt $W/sub/b.txt $W/sub/deep/c.txt; [ "$(find $W/sub -name "*.txt" | wc -l)" = 3 ]'
run tar-roundtrip       'mkdir -p $W/tree && echo TDATA > $W/tree/f.txt && tar -cf $W/t.tar -C $W tree && mkdir $W/out && tar -xf $W/t.tar -C $W/out && cmp $W/tree/f.txt $W/out/tree/f.txt'
run gzip-roundtrip      'cp /lib/x86_64-linux-gnu/libc.so.6 $W/big && gzip -c $W/big > $W/big.gz && gzip -dc $W/big.gz | cmp - $W/big'
run string-ops          'v=hello-world; [ "${v:0:5}" = hello ] && [ "${v#hello-}" = world ] && [ ${#v} -eq 11 ]'
run arrays              'a=(x y z); [ "${a[1]}" = y ] && [ ${#a[@]} -eq 3 ]'
run exit-codes          'false; [ $? -eq 1 ]; true; [ $? -eq 0 ]'
run xargs-basic         '[ "$(printf "a b" | xargs -n1 echo | wc -l)" = 2 ]'
run mktemp-file         'f=$(mktemp) && echo zz > $f && grep -q zz $f && rm $f'
run dirname-basename    '[ "$(basename /usr/bin/ls)" = ls ] && [ "$(dirname /usr/bin/ls)" = /usr/bin ]'
run tee-pipe            'echo via-tee | tee $W/tee1 | grep -q via-tee && grep -q via-tee $W/tee1'
run date-runs           'y=$(date +%Y); [ ${#y} -eq 4 ]'
run rm-rf               'mkdir -p $W/del/x && touch $W/del/x/f && rm -rf $W/del && [ ! -e $W/del ]'

echo "SMOKE-DONE total=$T ok=$K"
