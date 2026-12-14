#!/usr/bin/env python3
"""Privacy check of the Performance Monitor diagnostic report.
A client connected to a fake server (127.0.0.1) writes the report; it must not contain address/user name/room/password.
Use:  python tests/perf_privacy.py <Sona.exe>      (offscreen, isolated profile; does not touch a running Sona)"""
import json, os, subprocess, sys, tempfile, time

exe = sys.argv[1]
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PORT = "17777"
SECRET_USER = "gizlikullanici77"
SECRET_PASS = "test"
prof = tempfile.mkdtemp(prefix="perfpriv-")
diag = os.path.join(prof, "diag.json")
srv = subprocess.Popen([sys.executable, os.path.join(root, "tools", "mock_server.py"), "--port", PORT],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1.5)
env = dict(os.environ, TELSIZ_MULTI="1", TELSIZ_PROFILE_DIR=prof, TELSIZ_NULL_AUDIO="1", QT_QPA_PLATFORM="offscreen",
           TELSIZ_AUTOCONNECT=f"127.0.0.1:{PORT}|{SECRET_USER}|{SECRET_PASS}|legacy", TELSIZ_PERF_DIAG=diag)
cli = subprocess.Popen([exe], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    for _ in range(40):
        if os.path.exists(diag) and os.path.getsize(diag) > 0: break
        time.sleep(0.5)
finally:
    cli.kill(); srv.kill()
if not os.path.exists(diag):
    print("FAIL: no report written"); sys.exit(1)
txt = open(diag, encoding="utf-8").read()
data = json.loads(txt)
bad = [w for w in (SECRET_USER, SECRET_PASS, "127.0.0.1", PORT, "localhost", "password", "token") if w.lower() in txt.lower()]
# 'test' password: also occurs in words such as 'latest'; check whole words only
import re
bad = [w for w in bad if w != SECRET_PASS] + (["parola:test"] if re.search(r'"test"', txt) else [])
print("report size:", len(txt), "B; anahtarlar:", sorted(data.keys()))
if bad:
    print("FAIL: gizlilik ihlali:", bad); sys.exit(1)
assert data["transportEncrypted"] is False and data["latest"]["connState"] in (1, 2)
print("PASS: report has no personal data; connection state", data["latest"]["connState"])
