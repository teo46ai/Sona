#!/usr/bin/env python3
"""Iteration 15.2.2 E3: saved automatic sign-in flow at startup (real tryAutoConnect path, temporary profile).

Scenarios (127.0.0.1 only, synthetic server; no real account/server):
  gecerli   saved correct password   -> the login screen is NEVER built, the main interface opens
  yanlis    saved wrong password     -> login screen with error text (authentication not skipped)
  kapali    no server (refused)      -> login screen with error text; no freeze
  askida    server accepting TCP but not answering -> main interface + status strip while connecting; Cancel returns to login
  tls       pinned fingerprint + server not speaking TLS -> TLS error, login screen
  kapali_oto automatic sign-in off    -> straight to the login screen

    python tests/startup_autologin.py --exe C:/telsiz-build/client/Sona.exe
"""
import argparse, base64, ctypes, json, os, shutil, socket, subprocess, sys, tempfile, threading, time
from ctypes import wintypes

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def protect(pw):
    """Equivalent of SecureStore::protect (dp1:): Windows DPAPI + the application's extra entropy."""
    class BLOB(ctypes.Structure):
        _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]
    def blob(b):
        buf = ctypes.create_string_buffer(b, len(b)); return BLOB(len(b), ctypes.cast(buf, ctypes.POINTER(ctypes.c_char))), buf
    data, _k1 = blob(pw.encode()); ent, _k2 = blob(b"Telsiz/v1/server-password"); out = BLOB()
    if not ctypes.windll.crypt32.CryptProtectData(ctypes.byref(data), "Telsiz", ctypes.byref(ent), None, None, 1, ctypes.byref(out)):
        raise OSError("CryptProtectData")
    enc = ctypes.string_at(out.pbData, out.cbData); ctypes.windll.kernel32.LocalFree(out.pbData)
    return "dp1:" + base64.b64encode(enc).decode()


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def profile(work, port=None, pw="test", legacy=True, pin=""):
    ini = "[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\n"
    if port:
        lst = [{"name": "yerel", "host": "127.0.0.1", "port": port, "username": "otogiris", "password": protect(pw),
                "autoConnect": True, "pin": pin, "legacyInsecure": legacy}]
        js = json.dumps(lst, separators=(",", ":")).replace("\\", "\\\\").replace('"', '\\"')
        ini += '\n[servers]\nlist="@ByteArray(' + js + ')"\n'
    os.makedirs(os.path.join(work, "Telsiz"), exist_ok=True)
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f: f.write(ini)


class Silent:
    """Accepts the TCP connection and never answers (hanging server) or sends garbage instead of TLS."""
    def __init__(self, garbage=False):
        self.s = socket.socket(); self.s.bind(("127.0.0.1", 0)); self.s.listen(8)
        self.port, self.garbage, self.conns = self.s.getsockname()[1], garbage, []
        threading.Thread(target=self.loop, daemon=True).start()
    def loop(self):
        while True:
            try: c, _ = self.s.accept()
            except OSError: return
            self.conns.append(c)
            if self.garbage:
                try: c.sendall(b"HTTP/1.1 400 Bad Request\r\n\r\n" * 4); c.close()
                except OSError: pass
    def close(self):
        for c in self.conns:
            try: c.close()
            except OSError: pass
        self.s.close()


def run(exe, case, steps, prof_args, srv_args=None):
    work = tempfile.mkdtemp(prefix=f"sona-oto-{case}-")
    metrics = os.path.join(work, "m.jsonl")
    srv = silent = None
    port = None
    if srv_args is not None:
        port = free_port()
        srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                                "--channels", "3", "--users", "10", "--history", "50"] + srv_args,
                               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        time.sleep(0.5)
    elif prof_args.pop("silent", None) is not None:
        silent = Silent(garbage=prof_args.pop("garbage", False)); port = silent.port
    elif prof_args.pop("closed", None) is not None:
        port = free_port()   # nobody listening: connection refused
    profile(work, port if prof_args.pop("saved", True) else None, **prof_args)
    env = dict(os.environ, TELSIZ_PROFILE_DIR=work, TELSIZ_MULTI="1", TELSIZ_NULL_AUDIO="1", QT_QPA_PLATFORM="offscreen",
               QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
               TELSIZ_UI_METRICS=metrics, TELSIZ_UI_METRICS_OBJ="0", TELSIZ_LINKPREVIEW_OFFLINE="1", TELSIZ_UI_BENCH=steps)
    env.pop("TELSIZ_AUTOCONNECT", None)
    t0 = time.time()
    try:
        p = subprocess.run([exe], env=env, capture_output=True, timeout=90)
        rc = p.returncode
    except subprocess.TimeoutExpired:
        rc = "timeout"
    finally:
        if srv: srv.kill()
        if silent: silent.close()
    rec = []
    if os.path.exists(metrics):
        for line in open(metrics, encoding="utf-8"):
            try: rec.append(json.loads(line))
            except ValueError: pass
    shutil.rmtree(work, ignore_errors=True)
    g = {r["label"]: r for r in rec if r.get("type") == "geom"}
    marks = {r["name"]: r["t"] for r in rec if r.get("type") == "mark"}
    return rc, g, marks, time.time() - t0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.environ.get("SONA_EXE", "C:/telsiz-build/client/Sona.exe"))
    a = ap.parse_args()
    if not os.path.exists(a.exe):
        print("binary not found:", a.exe); return 2
    fails = []

    def need(cond, msg):
        if not cond: fails.append(msg)

    G = "geom:connectLoader:"
    cases = [
        ("gecerli", G + "early;waitsession:15000;" + G + "late;quit", {}, []),
        ("yanlis", G + "early;wait:4000;" + G + "late;quit", {"pw": "yanlis-sifre"}, []),
        ("kapali", G + "early;wait:2000;" + G + "mid;wait:9000;" + G + "late;quit", {"closed": 1}, None),
        ("askida", "wait:1500;" + G + "mid;app:disconnectFromServer;wait:800;" + G + "late;quit", {"silent": 1}, None),
        ("tls", G + "early;wait:4000;" + G + "late;quit", {"silent": 1, "garbage": True, "legacy": False, "pin": "ab" * 32}, None),
        ("kapali_oto", G + "early;wait:500;" + G + "late;quit", {"saved": False}, None),
    ]
    for name, steps, prof, srv in cases:
        rc, g, marks, dt = run(a.exe, name, steps, dict(prof), srv)
        e, m, l = g.get("early"), g.get("mid"), g.get("late")
        show = lambda r: None if not r else {k: r.get(k) for k in ("active", "loads", "state", "autoConnecting", "mainShown", "banner", "status", "error")}
        print(f"  {name:10s} rc={rc} time={dt:.1f}s session={marks.get('session')} first={show(e or m)} last={show(l)}")
        need(rc == 0, f"{name}: exit code {rc}")
        need(l is not None and l.get("found"), f"{name}: no report")
        if not l: continue
        if name == "gecerli":
            need(l["loads"] == 0, "valid: the sign-in screen was created (must not appear on automatic sign-in)")
            need(l["state"] == 2 and l["mainShown"], "valid: the main UI did not open")
        elif name in ("yanlis", "kapali", "tls"):
            need(l["state"] == 0 and l["active"] and l["loads"] >= 1, f"{name}: did not return to the sign-in screen")
            need(l["error"] != "", f"{name}: no error text")
            need(not l["autoConnecting"], f"{name}: did the automatic sign-in flag clear")
        if name == "kapali":   # no freeze while unable to connect: main interface + status strip (Cancel) stay visible
            need(m is not None and m["state"] in (0, 1) and (m["state"] == 0 or m["banner"]), "off: no status strip while connecting")
        if name == "askida":
            need(m is not None and m["state"] == 1 and m["autoConnecting"] and m["loads"] == 0 and m["banner"],
                 "suspended: main UI + status strip expected while connecting")
            need(l["state"] == 0 and l["active"], "suspended: Cancel did not return to the sign-in screen")
        elif name == "kapali_oto":
            need(e is not None and e["active"] and e["state"] == 0, "off_auto: the sign-in screen did not open")
    if fails:
        print("FAILED:", " | ".join(fails)); return 1
    print("AUTOMATIC SIGN-IN TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
