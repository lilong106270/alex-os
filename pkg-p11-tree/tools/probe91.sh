#!/usr/bin/bash
echo == git-probe
/usr/bin/git --version
rm -rf /tmp/grepo /tmp/gclone
mkdir -p /tmp/grepo && cd /tmp/grepo
/usr/bin/git init -q
echo "hello-git-42" > f.txt
/usr/bin/git add f.txt
/usr/bin/git -c user.name=t -c user.email=t@t commit -qm "first"
/usr/bin/git log --oneline | grep -q "first" && echo GIT-LOG-OK
/usr/bin/git status --short | grep -q . && echo GIT-DIRTY || echo GIT-STATUS-CLEAN
echo "line2" >> f.txt
/usr/bin/git diff --stat | grep -q "f.txt" && echo GIT-DIFF-OK
cd /tmp && /usr/bin/git clone -q grepo gclone
ls /tmp/gclone/f.txt && echo GIT-CLONE-OK
/usr/bin/git -C /tmp/gclone log --oneline | grep -q "first" && echo GIT-CLONE-LOG-OK
echo GIT-DONE
