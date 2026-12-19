#!/usr/bin/env python3
"""
QML interface regression test (iteration 7) — real application binary, without opening a window.

  python tests/ui_regression.py --exe C:/telsiz-build/client/Sona.exe

QT_QPA_PLATFORM=offscreen + software scene graph, isolated profile (TELSIZ_PROFILE_DIR), null audio, single instance
check off; tools/ui_synth_server.py provides synthetic data. TELSIZ_UI_BENCH scenario:
  connect -> open/close dialogs 20 times -> room switches -> scrolling -> reconnect 5 times ->
  open/close the stream tile 5 times -> hide/show the window -> quit
Checks:
  1. the process exits with code 0 without timeout (media engines stop safely at shutdown)
  2. no QML error/warning in the log: binding loop, TypeError, ReferenceError, undefined property, component error
  3. after open/close cycles the live QObject count returns to the start (no leak; after garbage collection)
  4. the startup marks (engine, first_frame, session, chat_filled) exist
"""
import argparse, json, os, re, shutil, socket, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BAD = re.compile(r"Binding loop|TypeError|ReferenceError|Cannot read propert|is not a function|is not defined|"
                 r"Component is not ready|Unable to assign|Cannot assign|QQmlComponent|Invalid property|"
                 r"non-existent property|Error:", re.I)
# Known, unrelated Qt/platform messages (offscreen platform and software render)
IGNORE = re.compile(r"offscreen|This plugin does not support|propagateSizeHints|QFont::|fontconfig|"
                    r"Could not find the Qt platform plugin|QWindowsContext|DirectWrite", re.I)

# Each cycle runs twice: the first round fills first use caches (e.g. drop-down list), in the second the live
# QObject count must not grow (leak). No chat flow: new message rows must not pollute the count.
SCENARIO = ("waitsession:20000;wait:1500;"
            "dialogs:10;snapshot:dialogs1;dialogs:10;snapshot:dialogs2;"
            "popups:6;snapshot:popups1;popups:6;snapshot:popups2;"
            "perf:8;snapshot:perf1;perf:8;snapshot:perf2;"
            "channels:10;select:0;scroll:1;ime;"
            # Iteration 21.1: language change while connected (RTL included); the object count must not grow between two rounds
            "lang:ar;lang:ja;lang:de;lang:tr;snapshot:lang1;lang:he;lang:zh_CN;lang:hi;lang:tr;snapshot:lang2;"
            "reconnect:3;wait:1500;snapshot:reconnect1;reconnect:3;wait:1500;snapshot:reconnect2;"
            "watch:4:1000;wait:800;snapshot:watch1;watch:4:1000;wait:800;snapshot:watch2;"
            "stagecheck:1000;wait:500;"
            "hide;idle:1500:hidden;show;wait:500;quit")


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.environ.get("SONA_EXE", "C:/telsiz-build/client/Sona.exe"))
    ap.add_argument("--leak-tolerance", type=int, default=150, help="allowed growth of live QObjects")
    a = ap.parse_args()
    if not os.path.exists(a.exe):
        print("binary not found:", a.exe); return 2
    work = tempfile.mkdtemp(prefix="sona-uireg-")
    os.makedirs(os.path.join(work, "Telsiz"))
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
        f.write("[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\n")
    metrics = os.path.join(work, "metrics.jsonl")
    port = free_port()
    srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                            "--channels", "6", "--users", "40", "--history", "300", "--file-every", "9", "--stream-user",
                            "--churn", "3", "--at", "4", "--dur", "60"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    time.sleep(0.6)
    env = dict(os.environ)
    env.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "TELSIZ_NO_CAPTURE": "1", "QT_QPA_PLATFORM": "offscreen",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
                "QT_FORCE_STDERR_LOGGING": "1", "TELSIZ_UI_METRICS": metrics, "TELSIZ_UI_METRICS_OBJ": "0",
                "TELSIZ_UI_BENCH": SCENARIO, "TELSIZ_AUTOCONNECT": f"127.0.0.1:{port}|regtest|test|legacy"})
    fails = []
    try:
        p = subprocess.run([a.exe], env=env, capture_output=True, timeout=150)
        log = (p.stdout + p.stderr).decode("utf-8", "replace")
        rc = p.returncode
    except subprocess.TimeoutExpired as e:
        log = ((e.stdout or b"") + (e.stderr or b"")).decode("utf-8", "replace")
        rc = "timeout"
    finally:
        srv.kill()
    if rc != 0: fails.append(f"exit code {rc}")
    bad = [l for l in log.splitlines() if BAD.search(l) and not IGNORE.search(l)]
    for l in bad[:20]: print("  QML:", l)
    if bad: fails.append(f"{len(bad)} QML error/warning lines")
    rec = []
    if os.path.exists(metrics):
        for line in open(metrics, encoding="utf-8"):
            try: rec.append(json.loads(line))
            except ValueError: pass
    marks = {r["name"] for r in rec if r.get("type") == "mark"}
    for m in ("engine", "first_frame", "session", "chat_filled"):
        if m not in marks: fails.append(f"mark missing: {m}")
    snaps = {r["label"]: r for r in rec if r.get("type") == "objects"}
    for k in ("dialogs", "popups", "perf", "reconnect", "watch", "lang"):
        s1, s2 = snaps.get(k + "1"), snaps.get(k + "2")
        if not s1 or not s2: fails.append(f"snapshot missing: {k}"); continue
        d = s2["qobjects"] - s1["qobjects"]
        print(f"  QObject {k}: round 1 {s1['qobjects']}, round 2 {s2['qobjects']} ({d:+d}); off-scene items"
              f"{s1['detached_items']} -> {s2['detached_items']}")
        if d > a.leak_tolerance: fails.append(f"{k}: QObject growth in the second round {d} > {a.leak_tolerance}")
    ime = [r for r in rec if r.get("type") == "ime"]
    if not ime or not all(ime[0].get(k) for k in ("held", "committed", "sent")): fails.append(f"IME senaryosu: {ime}")
    if not any(r.get("type") == "stagecheck" for r in rec): fails.append("stagecheck did not run")
    errs = [r["msg"] for r in rec if r.get("type") == "error"]
    if errs: fails.append("scenario error:" + "; ".join(errs))
    shutil.rmtree(work, ignore_errors=True)
    if fails:
        print("FAILED:", " | ".join(fails)); return 1
    print("UI REGRESSION TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
