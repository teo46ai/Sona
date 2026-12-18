"""Compatibility (it. 24.9): a NEW client's protocol against an OLD (2.14.0 or earlier) server binary.

Use: python3 tests/server_long_chat_compat.py <OLD telsiz-server binary> <port> <work_dir>
(build the old server from the previous release source; this test is not part of the default suite because it needs that binary)
Checks: no ServerCaps (so the client keeps the 4000 byte limit and never sends ChatSendLong), unknown ClientCaps/ChatSendLong
are ignored without disconnecting, nothing is delivered or split, normal chat keeps working."""
import os, sys, struct, subprocess, time, socket, shutil
BIN, PORT, WORK = sys.argv[1], sys.argv[2], sys.argv[3]
sys.argv = ['x', BIN, PORT, WORK]
import server_long_chat as L
shutil.rmtree(L.DATA, ignore_errors=True); os.makedirs(WORK, exist_ok=True)
open(L.CONF, 'w').write(f"server_name = Old\nport = {PORT}\nbind = 127.0.0.1\npassword = {L.PASS}\nmax_users = 8\nhistory_size = 200\ndata_dir = {L.DATA}\nchannels = genel\n")
srv = L.start()
ok = True
def chk(c, m):
    global ok; ok &= bool(c); print(("  OK   " if c else "  FAIL"), m)
try:
    new = L.login("NewC"); other = L.login("OtherD", long_caps=False)
    chk(new.server_max is None, "old server: no ServerCaps (the new client keeps the 4000 byte limit)")
    chk(new.ok and other.ok, "old server accepts a client that sends ClientCaps")
    big = L.py_lines(1000)
    L.send_long(new, 1, big)
    time.sleep(1.0)
    got = [t for t, _ in other.drain(0.5) if t in (106, 139)]
    chk(not got, "old server ignores ChatSendLong (nothing delivered, nothing split)")
    new.send(5, struct.pack("<I", 1) + L.s("hello"))
    t, b = other.recv_type((106,))
    chk(L.R(b).chat(False)["text"] == "hello", "connection still works after the unknown message")
    new.drain(0.2)
    c = L.login("LateE")
    chk(c.ok, "old server still accepts logins")
finally:
    L.stop(srv)
print("RESULT:", "OK" if ok else "FAIL")
sys.exit(0 if ok else 1)
