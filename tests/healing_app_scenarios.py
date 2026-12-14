#!/usr/bin/env python3
"""Self-Healing Engine application level scenarios (iteration 10).

Real Sona.exe offscreen (QT_QPA_PLATFORM=offscreen, null audio, isolated profile, TELSIZ_MULTI=1) + tools/mock_server.py.
Does not touch the screen, microphone, keyboard, mouse, real audio/GPU hardware; does not affect a running Sona (terminates only
the processes it started). Fault injection: TELSIZ_FAULT (test only). Log: TELSIZ_HEALING_LOG=1.

  python tests/healing_app_scenarios.py <Sona.exe> [--only name[,name]]

Log line: HEALING mode=M fault=F ev=E why=W attempt=A measured=.. thr=.. dur=..ms act=K
  fault: 1 AudioUnusable 2 AudioStall 3 UdpDead 4 EncoderFatal 5 DecoderStuck
  ev:    1 Suspected 2 Cleared 3 WouldAct 4 Acted 5 Success 6 Failed 7 Cancelled 8 Deferred 9 Blocked 10 Renewed
"""
import argparse, os, re, shutil, socket, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QT_BIN = os.environ.get("SONA_QT_BIN", r"C:\Qt\6.8.3\msvc2022_64\bin")   # Qt bin directory; set SONA_QT_BIN on another machine
LINE = re.compile(r"HEALING mode=(\d+) fault=(\d+) ev=(\d+) why=(\d+) attempt=(\d+) measured=([\d.]+) thr=([\d.]+) dur=(\d+)ms act=(\d+)")


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def run(exe, name, mode, fault, seconds, server=True, video=False, password="test", extra=None):
    port = free_port()
    work = tempfile.mkdtemp(prefix="sona-heal-")
    srv = None
    if server:
        cmd = [sys.executable, os.path.join(ROOT, "tools", "mock_server.py"), "--port", str(port)]
        if video: cmd.append("--video")
        srv = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.0)
    env = dict(os.environ)
    env["PATH"] = QT_BIN + os.pathsep + env.get("PATH", "")
    env.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"), "QT_FORCE_STDERR_LOGGING": "1",
                "TELSIZ_HEALING": mode, "TELSIZ_HEALING_LOG": "1", "TELSIZ_ADAPTIVE": "off",
                "TELSIZ_AUTOCONNECT": f"127.0.0.1:{port}|healtest|{password}|legacy"})
    if fault: env["TELSIZ_FAULT"] = fault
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
    if srv: srv.kill(); srv.wait(timeout=10)
    shutil.rmtree(work, ignore_errors=True)
    ev = []
    for t, ln in lines:
        m = LINE.search(ln)
        if m: ev.append((t, int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5)), int(m.group(8))))
    inj = [(t, ln) for t, ln in lines if "FAULT " in ln]
    if fault and not fault.startswith("audio_openfail") and not inj:
        # HC-4: TELSIZ_FAULT works only in a -DTELSIZ_FAULT_INJECTION=ON build
        print(f"  WARNING [{name}]: no 'FAULT ... uygulandi' line; was the build made with TELSIZ_FAULT_INJECTION=ON?")
    return ev, inj, lines


def has(ev, fault, e): return any(f == fault and x == e for _, f, x, *_ in ev)
def first(ev, fault, e):
    for t, f, x, *_ in ev:
        if f == fault and x == e: return t
    return None


SCEN = []
def scen(fn): SCEN.append(fn); return fn


@scen
def healthy(exe):
    ev, inj, _ = run(exe, "healthy", "active", "", 45)
    return [("healthy 45 s (Active): no events", not [e for e in ev if e[2] not in (11,)], f"{len(ev)} olay")]


@scen
def audio_openfail(exe):
    ev, inj, _ = run(exe, "audio_openfail", "active", "audio_openfail:1", 40)
    ok = has(ev, 1, 4) and has(ev, 1, 5)
    ta, ts = first(ev, 1, 4), first(ev, 1, 5)
    return [("H1 microphone cannot open: Intervention + Success (via A-08)", ok, f"intervention {ta and round(ta,1)}s success {ts and round(ts,1)}s")]


@scen
def audio_stall(exe):
    ev, inj, _ = run(exe, "audio_stall", "active", "audio_stall:8", 50)
    ok = has(ev, 2, 4) and has(ev, 2, 5)
    return [("H2 silent callback stall: Intervention + Success", ok, f"injection {inj and round(inj[0][0],1)}s intervention {first(ev,2,4)} success {first(ev,2,5)}")]


@scen
def audio_stall_shadow(exe):
    ev, inj, _ = run(exe, "audio_stall_shadow", "shadow", "audio_stall:8", 40)
    return [("H2 Shadow: WouldAct only, no Intervention", has(ev, 2, 3) and not has(ev, 2, 4), f"{[(round(t,1),f,e) for t,f,e,*_ in ev]}")]


@scen
def udp_drop(exe):
    ev, inj, _ = run(exe, "udp_drop", "active", "udp_drop:10", 110)
    ok = has(ev, 3, 4) and has(ev, 3, 5)
    return [("H3 TCP alive/UDP dead: reconnect + Success by UDP progress", ok,
             f"injection {inj and round(inj[0][0],1)}s intervention {first(ev,3,4)} success {first(ev,3,5)} failed={has(ev,3,6)}")]


@scen
def udp_drop_shadow(exe):
    ev, inj, _ = run(exe, "udp_drop_shadow", "shadow", "udp_drop:10", 70)
    return [("H3 Shadow: WouldAct present, no Intervention", has(ev, 3, 3) and not has(ev, 3, 4), f"{[(round(t,1),f,e) for t,f,e,*_ in ev]}")]


@scen
def wrong_password(exe):
    ev, inj, _ = run(exe, "wrong_password", "active", "", 25, password="yanlis")
    return [("wrong password: 0 healing interventions", not [e for e in ev if e[2] in (1, 3, 4)], f"{len(ev)} olay")]


@scen
def server_down(exe):
    ev, inj, _ = run(exe, "server_down", "active", "", 30, server=False)
    return [("server unreachable: 0 healing interventions (the existing loop continues)", not [e for e in ev if e[2] in (1, 3, 4)], f"{len(ev)} olay")]


# H5 (decoder stuck) is NOT tested at application level: the tools/mock_server.py --video stream completes no frame in the current client
# (framesComplete = 0). H5 is verified with the real StreamSender -> StreamReceiver path in tests/test_healing_video.cpp.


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
    print("ALL APPLICATION SCENARIOS PASSED" if not bad else f"{bad} SCENARIOS FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
