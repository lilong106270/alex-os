#!/usr/bin/bash
echo == git-diag
rm -rf /tmp/gd && mkdir -p /tmp/gd && cd /tmp/gd
/usr/bin/git init -q
echo INIT-RC=$?
find .git -maxdepth 3 | sort
ls -la .git/objects/
echo "data42" > f.txt
/usr/bin/git hash-object -w f.txt
echo HASH-RC=$?
ls .git/objects/
mkdir -p .git/objects/ab && echo hi > .git/objects/ab/tmp_x && ls .git/objects/ab/
echo MANUAL-FANOUT-RC=$?
/usr/bin/git add f.txt
echo ADD-RC=$?
echo GIT-DIAG-DONE
