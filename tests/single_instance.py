#!/usr/bin/env python3
"""Iteration 16.2: single instance + window activation (SingleInstance::claimOrActivate).

Every scenario runs isolated with a temporary TELSIZ_PROFILE_DIR (lock and local socket name are per profile): no request
goes to the user's real Sona. Offscreen, null audio, synthetic server on 127.0.0.1 only.
  etkin     second start against an open + connected instance (normal / minimised / hidden): the second process exits fast with 0,
            the primary does NOT CLOSE, the window is visible and not minimised; the second process builds no QML/services (no metrics file)
  seri      5 consecutive + 3 concurrent starts: all exit, one primary
  cokme     the primary is killed (stale lock + socket left): the new start becomes primary
  ciftbas   two instances start at the same time: exactly one survives
  izole     two separate profiles at once: both survive
  eski      (16.3 H2) a new start while an imitation of the old version without a lock (≤16.1) listens on the same channel name: NO "quit"
            is sent to the old instance, it survives, the new process exits fast with 0 and builds no interface

    python tests/single_instance.py --exe C:/telsiz-build/client/Sona.exe
"""
import argparse, json, os, shutil, socket, subprocess, sys, tempfile, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from startup_autologin import protect   # saved password format (DPAPI) — same helper
HIDDEN, WINDOWED, MINIMIZED, MAXIMIZED = 0, 2, 3, 4


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def make_profile(port=None):
    work = tempfile.mkdtemp(prefix="sona-tek-")
    ini = "[ui]\ngraphicsApi=software\ncloseToTray=true\nstartMenuShortcut=false\n"
    if port:
        lst = [{"name": "yerel", "host": "127.0.0.1", "port": port, "username": "tekkopya", "password": protect("test"),
                "autoConnect": True, "pin": "", "legacyInsecure": True}]
        js = json.dumps(lst, separators=(",", ":")).replace("\\", "\\\\").replace('"', '\\"')
        ini += '\n[servers]\nlist="@ByteArray(' + js + ')"\n'
    os.makedirs(os.path.join(work, "Telsiz"), exist_ok=True)
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f: f.write(ini)
    return work


def env_for(work, metrics=None, steps=None):
    e = dict(os.environ, TELSIZ_PROFILE_DIR=work, TELSIZ_NULL_AUDIO="1", QT_QPA_PLATFORM="offscreen",
             QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"), TELSIZ_LINKPREVIEW_OFFLINE="1")
    for k in ("TELSIZ_MULTI", "TELSIZ_AUTOCONNECT", "TELSIZ_UI_METRICS", "TELSIZ_UI_BENCH"):
        e.pop(k, None)
    if metrics: e.update(TELSIZ_UI_METRICS=metrics, TELSIZ_UI_METRICS_OBJ="0")
    if steps: e["TELSIZ_UI_BENCH"] = steps
    return e


def read_jsonl(path):
    out = []
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            try: out.append(json.loads(line))
            except ValueError: pass
    return out


def wait_for(pred, timeout):
    t = time.time() + timeout
    while time.time() < t:
        if pred(): return True
        time.sleep(0.05)
    return False


def second(exe, work):
    """Second start: (exit code, duration s, whether a metrics file was created)"""
    m2 = os.path.join(work, "ikinci.jsonl")
    if os.path.exists(m2): os.remove(m2)
    t0 = time.time()
    try:
        rc = subprocess.run([exe], env=env_for(work, metrics=m2), capture_output=True, timeout=20).returncode
    except subprocess.TimeoutExpired:
        rc = "timeout"
    return rc, time.time() - t0, os.path.exists(m2)


def alive(p): return p.poll() is None


def kill(p):
    if alive(p):
        p.kill()
        try: p.wait(10)
        except subprocess.TimeoutExpired: pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.environ.get("SONA_EXE", "C:/telsiz-build/client/Sona.exe"))
    a = ap.parse_args()
    if not os.path.exists(a.exe):
        print("binary not found:", a.exe); return 2
    fails = []
    def need(cond, msg):
        if not cond: fails.append(msg)
    procs, dirs = [], []

    try:
        # ---------------------------------------------------------------- active + serial (connected session)
        port = free_port()
        srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                                "--channels", "3", "--users", "10", "--history", "50"],
                               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        procs.append(srv)
        time.sleep(0.5)
        w = make_profile(port); dirs.append(w)
        m = os.path.join(w, "birincil.jsonl")
        steps = ("waitsession:15000;snapshot:normal;wait:4000;minimize;snapshot:min;wait:4000;hide;snapshot:hid;"
                 "wait:4000;show;snapshot:burst;wait:9000;snapshot:end;quit")
        p = subprocess.Popen([a.exe], env=env_for(w, m, steps), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(p)
        snaps = lambda: {r.get("label") for r in read_jsonl(m) if r.get("type") == "objects"}
        acts = lambda: [r for r in read_jsonl(m) if r.get("type") == "event" and r.get("name") == "activate"]
        durs = []
        for label, want_before in (("normal", (WINDOWED, MAXIMIZED)), ("min", (MINIMIZED,)), ("hid", (HIDDEN,))):
            if not wait_for(lambda: label in snaps(), 30):
                need(False, f"active: the primary did not reach the '{label}' step"); break
            n0 = len(acts())
            rc, dt, made = second(a.exe, w)
            durs.append(dt)
            need(rc == 0, f"active/{label}: second process exit code {rc}")
            need(not made, f"active/{label}: the second process set up QML/metrics (heavy component)")
            need(wait_for(lambda: len(acts()) > n0, 3), f"active/{label}: the primary did not get the activation")
            ev = acts()[-1] if len(acts()) > n0 else {}
            print(f"  active/{label:6s} rc={rc} time={dt*1000:.0f} ms before={ev.get('before')} after={ev.get('after')}")
            need(ev.get("before") in want_before, f"active/{label}: previous visibility {ev.get('before')}")
            need(ev.get("after") in (WINDOWED, MAXIMIZED), f"etkin/{label}: pencere geri gelmedi ({ev.get('after')})")
            need(alive(p), f"active/{label}: the primary closed (must not restart)")
        if wait_for(lambda: "burst" in snaps(), 30):
            n0 = len(acts())
            seq = [second(a.exe, w) for _ in range(5)]
            par = [subprocess.Popen([a.exe], env=env_for(w), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                   for _ in range(3)]
            prc = []
            for q in par:
                try: prc.append(q.wait(20))
                except subprocess.TimeoutExpired: prc.append("timeout"); kill(q)
            durs += [d for _, d, _ in seq]
            need(all(r == 0 for r, _, _ in seq) and all(r == 0 for r in prc), f"serial: exit codes {[r for r,_,_ in seq]} {prc}")
            need(wait_for(lambda: len(acts()) >= n0 + 8, 5), f"serial: activations {len(acts()) - n0}/8")
            need(alive(p), "serial: the primary closed")
            print(f"  serial    5 sequential + 3 concurrent: activations {len(acts()) - n0}/8")
        else:
            need(False, "serial: the primary did not reach the 'burst' step")
        try: prc = p.wait(40)
        except subprocess.TimeoutExpired: prc = "timeout"; kill(p)
        rec = read_jsonl(m)
        marks = {r["name"] for r in rec if r.get("type") == "mark"}
        need(prc == 0, f"active: primary exit code {prc}")
        need("end" in snaps(), "etkin: birincil senaryoyu bitirmedi")
        need("session" in marks or any(r.get("label") == "normal" for r in rec), "active: session not established")
        sess = sum(1 for r in rec if r.get("type") == "mark" and r.get("name") == "session")
        need(sess <= 1, f"etkin: oturum yeniden kuruldu ({sess})")
        if durs:
            durs.sort()
            print(f"  second process time: median {durs[len(durs)//2]*1000:.0f} ms, max {durs[-1]*1000:.0f} ms")
            need(durs[-1] < 3.0, f"the second process exited slowly ({durs[-1]:.2f} s)")
        kill(srv)

        # ---------------------------------------------------------------- cokme
        w = make_profile(); dirs.append(w)
        p1 = subprocess.Popen([a.exe], env=env_for(w, os.path.join(w, "c1.jsonl"), "wait:60000;quit"),
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(p1)
        need(wait_for(lambda: os.path.exists(os.path.join(w, "sona-instance.lock")), 20), "crash: no lock file was created")
        time.sleep(1.5)
        kill(p1)   # TerminateProcess: the lock file stays on disk
        stale = os.path.exists(os.path.join(w, "sona-instance.lock"))
        p2 = subprocess.Popen([a.exe], env=env_for(w, os.path.join(w, "c2.jsonl"), "wait:4000;quit"),
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(p2)
        try: rc2 = p2.wait(40)
        except subprocess.TimeoutExpired: rc2 = "timeout"; kill(p2)
        c2 = read_jsonl(os.path.join(w, "c2.jsonl"))
        print(f"  crash     stale lock={stale} new copy rc={rc2} UI set up={bool(c2)}")
        need(rc2 == 0 and bool(c2), "crash: the new copy after a crashed one did not become primary")

        # ---------------------------------------------------------------- ciftbas
        w = make_profile(); dirs.append(w)
        pair = [subprocess.Popen([a.exe], env=env_for(w, os.path.join(w, f"d{i}.jsonl"), "wait:5000;quit"),
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for i in range(2)]
        procs += pair
        rcs = []
        for q in pair:
            try: rcs.append(q.wait(40))
            except subprocess.TimeoutExpired: rcs.append("timeout"); kill(q)
        ui = [bool(read_jsonl(os.path.join(w, f"d{i}.jsonl"))) for i in range(2)]
        print(f"  twostart  rc={rcs} with UI={ui}")
        need(rcs == [0, 0] and sum(ui) == 1, f"twostart: exactly one copy expected (rc={rcs}, ui={ui})")

        # ---------------------------------------------------------------- izole
        ws = [make_profile(), make_profile()]; dirs += ws
        iso = [subprocess.Popen([a.exe], env=env_for(x, os.path.join(x, "i.jsonl"), "wait:5000;quit"),
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for x in ws]
        procs += iso
        rcs = []
        for q in iso:
            try: rcs.append(q.wait(40))
            except subprocess.TimeoutExpired: rcs.append("timeout"); kill(q)
        ui = [bool(read_jsonl(os.path.join(x, "i.jsonl"))) for x in ws]
        print(f"  isolated  rc={rcs} with UI={ui}")
        need(rcs == [0, 0] and all(ui), "isolated: separate profiles blocked each other")

        # ---------------------------------------------------------------- old
        if os.name == "nt":
            import threading
            from multiprocessing.connection import Listener
            pipes = lambda: {n for n in os.listdir("\\\\.\\pipe\\") if n.startswith("sona-tek-")}
            w = make_profile(); dirs.append(w)
            before = pipes()
            p1 = subprocess.Popen([a.exe], env=env_for(w, os.path.join(w, "e1.jsonl"), "wait:60000;quit"),
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            procs.append(p1)
            new = set()
            wait_for(lambda: bool(new.update(pipes() - before) or new), 20)   # channel name of this profile
            kill(p1)   # the channel closes; the lock stays stale (no owner)
            got, conns = [], []
            if len(new) == 1:
                name = new.pop()
                lst = Listener("\\\\.\\pipe\\" + name, family="AF_PIPE")   # old version: no lock, channel only
                def serve():
                    try:
                        while True:
                            c = lst.accept(); conns.append(c)
                            try:
                                while c.poll(3): got.append(c.recv_bytes())
                            except (EOFError, OSError): pass
                    except OSError: pass
                th = threading.Thread(target=serve, daemon=True); th.start()
                rc, dt, ui = second(a.exe, w)
                time.sleep(0.5)
                quit_sent = any(b.startswith(b"quit") for b in got)
                print(f"  old       rc={rc} time={dt*1000:.0f} ms ui={ui} sent to old={got!r}")
                need(rc == 0 and not ui and dt < 3.0, f"old: the new process did not exit quickly / set up UI (rc={rc}, {dt:.2f} s)")
                need(not quit_sent, "old: quit was sent to the old version (the running copy would close)")
                need(bool(conns), "old: the old version was not detected (channel not connected)")
                lst.close()
            else:
                need(False, f"old: profile channel name not found ({new})")
    finally:
        for q in procs: kill(q)
        time.sleep(0.3)
        for d in dirs: shutil.rmtree(d, ignore_errors=True)

    if fails:
        print("FAILED:" + " | ".join(fails)); return 1
    print("SINGLE INSTANCE TEST PASSED"); return 0


if __name__ == "__main__":
    sys.exit(main())
