#!/usr/bin/bash
echo == py-probe
/usr/bin/python3.12 --version
/usr/bin/python3.12 -c "print('PY-HELLO-42')"
/usr/bin/python3 -c "import sys, os, json, re, math, collections, itertools, pathlib, hashlib, base64, struct; print('PY-IMPORTS-OK')"
cat > /tmp/pyscript.py <<'PYEOF'
import json, hashlib
data = {"n": 6 * 7, "s": "alex"}
blob = json.dumps(data, sort_keys=True).encode()
print("PY-SCRIPT-JSON-" + hashlib.sha256(blob).hexdigest()[:8])
with open("/tmp/pyout.txt", "w") as fh:
    fh.write("PY-FILE-OK\n")
print("PY-SCRIPT-DONE")
PYEOF
/usr/bin/python3.12 /tmp/pyscript.py
cat /tmp/pyout.txt
echo PY-DONE
