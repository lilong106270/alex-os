#!/usr/bin/bash
# o92 probe: unmodified sqlite3 3.45.1 CLI - version, DDL/DML, query.
export HOME=/tmp
echo "DB-START"
sqlite3 --version > /tmp/dbout.txt 2>&1
grep -q "3.45.1" /tmp/dbout.txt && echo SQLITE-VERSION-OK
rm -f /tmp/t.db
sqlite3 /tmp/t.db "CREATE TABLE t(a INTEGER PRIMARY KEY, b TEXT); INSERT INTO t VALUES (42, 'alex'); INSERT INTO t VALUES (7, 'os');" >> /tmp/dbout.txt 2>&1 && echo SQLITE-CREATE-OK
out=$(sqlite3 /tmp/t.db "SELECT b FROM t WHERE a=42;")
[ "$out" = "alex" ] && echo SQLITE-SELECT-OK
cnt=$(sqlite3 /tmp/t.db "SELECT count(*) FROM t;")
[ "$cnt" = "2" ] && echo SQLITE-COUNT-OK
sqlite3 /tmp/t.db "UPDATE t SET b='os2' WHERE a=7; DELETE FROM t WHERE a=7;" >> /tmp/dbout.txt 2>&1
cnt2=$(sqlite3 /tmp/t.db "SELECT count(*) FROM t;")
[ "$cnt2" = "1" ] && echo SQLITE-UPDATE-OK
echo SQLITE-DONE
