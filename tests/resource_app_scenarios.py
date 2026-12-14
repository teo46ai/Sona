#!/usr/bin/env python3
"""Resource management application level scenarios (iteration 11).

Real Sona.exe (TELSIZ_FAULT_INJECTION=ON test build) offscreen (QT_QPA_PLATFORM=offscreen, null audio, isolated
profile, TELSIZ_MULTI=1) + tools/mock_server.py. Does not touch the screen, microphone, keyboard, mouse, real audio/GPU hardware;
does not affect a running Sona (terminates only the processes it started). Window hiding: TELSIZ_HIDE (test only).

  python tests/resource_app_scenarios.py <Sona.exe> [--only name[,name]]

Log line: RESOURCE mode=M flags=0xF why=W apply=A window=S stage=G rx=N
  flags: 1 pause presentation, 2 throttle transfer, 4 hidden interface quiet
  window: 0 visible 1 unfocused 2 minimised 3 hidden
"""
import argparse, os, re, shutil, socket, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QT_BIN = os.environ.get("SONA_QT_BIN", r"C:\Qt\6.8.3\msvc2022_64\bin")   # Qt bin directory; set SONA_QT_BIN on another machine
LINE = re.compile(r"RESOURCE mode=(\d+) flags=0x([0-9a-f]+) why=(\d+) apply=(\d) window=(\d) stage=(\d) rx=(\d+)")


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def run(exe, mode, seconds, hide="", profile="", video=False, extra=None):
    port = free_port()
    work = tempfile.mkdtemp(prefix="sona-res-")
    cmd = [sys.executable, os.path.join(ROOT, "tools", "mock_server.py"), "--port", str(port)]
    if video: cmd.append("--video")
    srv = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.0)
    env = dict(os.environ)
    env["PATH"] = QT_BIN + os.pathsep + env.get("PATH", "")
    env.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"), "QT_FORCE_STDERR_LOGGING": "1",
                "TELSIZ_RESOURCE": mode, "TELSIZ_RESOURCE_LOG": "1", "TELSIZ_ADAPTIVE": "off", "TELSIZ_HEALING": "off",
                "TELSIZ_AUTOCONNECT": f"127.0.0.1:{port}|restest|test|legacy"})
    if hide: env["TELSIZ_HIDE"] = hide
    if extra: env.update(extra)
    t0 = time.time()
    p = subprocess.Popen([exe], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    lines = []
    def reader():
        for ln in p.stdout: lines.append((time.time() - t0, ln.rstrip()))
    th = threading.Thread(target=reader, daemon=True); th.start()
    time.sleep(seconds)
    p.kill(); p.wait(timeout=10)
    th.join(timeout=3)
    srv.kill(); srv.wait(timeout=10)
    shutil.rmtree(work, ignore_errors=True)
    ev = []
    for t, ln in lines:
        m = LINE.search(ln)
        if m: ev.append((t, int(m.group(1)), 0, 0, int(m.group(2), 16), int(m.group(3)), int(m.group(4)), int(m.group(5)), int(m.group(7))))
    return ev, lines


# home line: (t, mode, profile, eff, flags, why, apply, window, rx)
SCEN = []
def scen(fn): SCEN.append(fn); return fn


@scen
def off(exe):
    ev, _ = run(exe, "off", 14, hide="4,9")
    return [("Kapalı: gizle/göster sırasında RESOURCE kararı 0", not ev, f"{len(ev)} olay")]


@scen
def shadow(exe):
    ev, _ = run(exe, "shadow", 14, hide="4,9")
    hid = [e for e in ev if e[7] == 3]
    return [("Gölge: gizlenince istek hesaplanır (bayrak 4) ama apply=0 (dolaylı müdahale yok)",
             bool(hid) and all(e[4] & 4 for e in hid) and all(e[6] == 0 for e in ev), f"{[(round(e[0],1), hex(e[4]), e[6]) for e in ev]}")]


@scen
def active_hide_show(exe):
    ev, _ = run(exe, "active", 16, hide="4,10")
    hid = [e for e in ev if e[7] == 3]
    back = [e for e in ev if e[7] == 0 and e[0] > 9]
    ok = bool(hid) and hid[0][4] & 4 and hid[0][6] == 1 and bool(back) and back[-1][4] == 0
    return [("Active: E3 applied when hidden; flags cleared when shown again", ok, f"{[(round(e[0],1), hex(e[4]), e[6], e[7]) for e in ev]}")]


@scen
def active_watched_hide_show(exe):
    # E2: hide/show WHILE a stream is watched. Mock server --video: user 2 (Mehmet) is streaming; TELSIZ_AUTOWATCH=2.
    # rx=1 expected; hidden E1+E2+E3 (0x7), 0 when shown again. With the ReceiverSet change behaviour must match the baseline.
    ev, lines = run(exe, "active", 18, hide="6,12", video=True, extra={"TELSIZ_AUTOWATCH": "2"})
    hid = [e for e in ev if e[7] == 3 and e[0] > 4]   # the hidden->visible transition at startup (rx=0) does not count
    back = [e for e in ev if e[7] == 0 and e[0] > 10]
    ok = bool(hid) and hid[0][8] == 1 and hid[0][4] & 7 == 7 and hid[0][6] == 1 and bool(back) and back[-1][4] == 0
    crash = any("ASSERT" in ln or "Fatal" in ln for _, ln in lines)
    return [("Active + watched stream: flags 7 (rx=1) when hidden; 0 when shown; no crash/assert", ok and not crash,
             f"{[(round(e[0],1), hex(e[4]), e[6], e[7], e[8]) for e in ev]}")]


@scen
def normal_visible_idle(exe):
    ev, _ = run(exe, "active", 20)
    late = [e for e in ev if e[0] > 1.5]   # the ms long Hidden→Visible transition before the first show does not count
    return [("Aktif + Normal + görünür/boşta: ilk gösterimden sonra karar değişimi ve eylem yok; son durum flags=0",
             not late and (not ev or ev[-1][4] == 0), f"{[(round(e[0],1), hex(e[4])) for e in ev]}")]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe"); ap.add_argument("--only", default="")
    a = ap.parse_args()
    only = set(filter(None, a.only.split(",")))
    bad = 0
    for fn in SCEN:
        if only and fn.__name__ not in only: continue
        print(f"== {fn.__name__}", flush=True)
        try:
            res = fn(a.exe)
        except Exception as e:
            res = [(f"{fn.__name__} istisna", False, repr(e))]
        for desc, ok, info in res:
            print(f"  [{'PASSED' if ok else 'FAILED'}] {desc}  -> {info}", flush=True)
            bad += 0 if ok else 1
    print("ALL RESOURCE MANAGEMENT SCENARIOS PASSED" if not bad else f"{bad} SCENARIOS FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
