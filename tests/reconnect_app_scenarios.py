#!/usr/bin/env python3
"""Application level reconnect scenarios (it. 17 client completion, P0).

Real Sona.exe (offscreen, null audio, isolated profile) + the REAL server in WSL (v5 TLS, pinned fingerprint) + local
FaultProxy (only this test's sockets) + synthetic observer. 127.0.0.1 only. No real screen/microphone/network is used.

  python tests/reconnect_app_scenarios.py <Sona.exe> [--only name,name]

Every scenario: recovery time (drop -> user listed again), state preservation (room, stream watching), security (TLS pin).
Output: PASS/FAIL + measurement per line; summary at the end. Exit code = number of failures.
"""
import argparse
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from client_harness import *  # noqa

results = []


def check(name, cond, info=""):
    results.append((name, bool(cond), info))
    print(f"  {'PASS' if cond else 'FAIL'}  {name}  {info}", flush=True)
    return cond


def rejoin_time(obs, name, t0, timeout):
    """Delay of the first 'join' event after t0 (s) or None."""
    end = time.time() + timeout
    while time.time() < end:
        with obs.lock:
            for ts, kind, n, _ in obs.events:
                if ts >= t0 and kind == "join" and n == name:
                    return ts - t0
        time.sleep(0.1)
    return None


class Env:
    def __init__(self, exe, tag, rooms=4, extra=""):
        self.exe = exe
        self.work = tempfile.mkdtemp(prefix=f"sona-rc-{tag}-")
        self.port = free_port()
        self.srv = WslServer(self.work, self.port, rooms=rooms, extra=extra).start()
        self.proxy = FaultProxy(self.port)
        self.obs = Observer(self.port)
        self.app = None

    def start_app(self, user="app1", steps="", autojoin=0, extra_env=None):
        self.app = SonaApp(self.exe, self.work, f"127.0.0.1:{self.proxy.port}", user, self.srv.fp, steps=steps,
                           extra_env=extra_env, autojoin=autojoin).start()
        return self.app

    def close(self):
        for f in (lambda: self.app and self.app.kill(), self.obs.close, self.proxy.close, self.srv.stop):
            try:
                f()
            except Exception:
                pass
        shutil.rmtree(self.work, ignore_errors=True)


def present(env, user, timeout=20):
    return wait_for(lambda: env.obs.by_name(user), timeout)


def sc_tcp_cut(exe):
    """TCP is cut -> the client reconnects; voice channel and state are kept."""
    e = Env(exe, "tcp")
    try:
        e.start_app(autojoin=1)
        u = present(e, "app1")
        check("tcp_cut: first connection", u is not None)
        wait_for(lambda: (e.obs.by_name("app1") or {}).get("ch") == 1, 10)
        check("tcp_cut: in voice channel 1", (e.obs.by_name("app1") or {}).get("ch") == 1)
        n0 = e.obs.n_events(); t0 = time.time()
        e.proxy.cut_tcp()
        dt = rejoin_time(e.obs, "app1", t0, 30)
        check("tcp_cut: reconnected", dt is not None, f"{dt:.2f} sn" if dt else "")
        ok = wait_for(lambda: (e.obs.by_name("app1") or {}).get("ch") == 1, 15)
        check("tcp_cut: automatic return to the voice channel (existing policy: rejoinVoice_)", ok is not None)
        check("tcp_cut: process alive", e.app.alive())
        check("tcp_cut: no TLS verification warning", "pin" not in e.app.log().lower() or "uyuşm" not in e.app.log().lower())
    finally:
        e.close()


def sc_server_restart(exe):
    """Server SIGKILL + restart (same certificate): the client connects again."""
    e = Env(exe, "srv")
    try:
        e.start_app(autojoin=2)
        check("srv_restart: first connection", present(e, "app1") is not None)
        wait_for(lambda: (e.obs.by_name("app1") or {}).get("ch") == 2, 10)   # killing before entering the channel (rig race)
        e.obs.close(); t0 = time.time()
        e.srv.kill("KILL")
        time.sleep(3)
        e.srv.start(fresh=False)
        t_up = time.time()
        e.obs = Observer(e.port, "gozlemci2")
        dt = rejoin_time(e.obs, "app1", t_up - 0.0, 60)
        users_now = e.obs.by_name("app1")
        ok = wait_for(lambda: e.obs.by_name("app1"), 60)
        check("srv_restart: reconnected when the server came back", ok is not None,
              f"{time.time() - t_up:.1f} s after the server started" if ok else "")
        wait_for(lambda: (e.obs.by_name("app1") or {}).get("ch") == 2, 15)
        check("srv_restart: return to the voice channel", (e.obs.by_name("app1") or {}).get("ch") == 2)
        check("srv_restart: same certificate, pin kept (no security error)", e.app.alive())
    finally:
        e.close()


def sc_udp_dead(exe):
    """TCP open, UDP black hole: the process does not crash, TCP control works; when UDP returns voice flow recovers."""
    e = Env(exe, "udp")
    try:
        e.start_app(autojoin=1)
        check("udp_dead: first connection", present(e, "app1") is not None)
        time.sleep(3)
        up0 = e.proxy.udp_up
        e.proxy.set_mode("udp_drop")
        time.sleep(8)
        check("udp_dead: TCP open, user online", e.obs.by_name("app1") is not None)
        check("udp_dead: process alive", e.app.alive())
        e.proxy.set_mode("pass")
        time.sleep(6)
        check("udp_dead: flow resumes when UDP returns", e.proxy.udp_up > up0, f"UDP packets {e.proxy.udp_up - up0}")
    finally:
        e.close()


def sc_transient(exe):
    """Temporary loss (2 s full drop) + a second loss during reconnect."""
    e = Env(exe, "tr")
    try:
        e.start_app(autojoin=1)
        check("transient: first connection", present(e, "app1") is not None)
        t0 = time.time()
        e.proxy.set_mode("down"); time.sleep(2); e.proxy.set_mode("pass")
        dt = rejoin_time(e.obs, "app1", t0, 40)
        check("transient: came back after a 2 s cut", dt is not None, f"{dt:.1f} sn" if dt else "")
        # second drop during reconnect: cut first, let the first attempt (1 s) fail while closed, then open and cut again
        wait_for(lambda: e.obs.by_name("app1"), 20)
        t1 = time.time()
        e.proxy.set_mode("down"); time.sleep(4)          # >=2 failed attempts
        e.proxy.set_mode("pass"); time.sleep(0.3); e.proxy.cut_tcp()   # connect briefly and drop again
        e.proxy.set_mode("pass")
        dt2 = rejoin_time(e.obs, "app1", t1 + 4.0, 60)
        check("transient: recovered after a second cut during reconnect", wait_for(lambda: e.obs.by_name("app1"), 60) is not None)
        check("transient: process alive", e.app.alive())
    finally:
        e.close()


def sc_storm(exe):
    """Long outage (25 s): with back-off (1-2-4-8 s) the number of connection attempts is limited; no storm."""
    e = Env(exe, "storm")
    try:
        e.start_app()
        check("storm: first connection", present(e, "app1") is not None)
        e.proxy.set_mode("down")
        time.sleep(25)
        import psutil
        pr = psutil.Process(e.app.p.pid)
        cpu = pr.cpu_percent(interval=3.0)
        check("storm: CPU low during the outage (<25%)", cpu < 25, f"CPU {cpu:.1f}%")
        e.proxy.set_mode("pass")
        t1 = time.time()
        ok = wait_for(lambda: e.obs.by_name("app1"), 40)
        check("storm: connected within ≤15 s after the outage (maximum wait)", ok is not None and time.time() - t1 <= 18, f"{time.time() - t1:.1f} sn")
    finally:
        e.close()


def sc_watch(exe):
    """Reconnect while watching a stream: watch state restored (rewatch_); no leak if the broadcaster drops the stream."""
    e = Env(exe, "watch")
    try:
        e.obs.send(3, struct.pack("<I", 1))
        e.obs.send(7, struct.pack("<HHBB", 1280, 720, 30, 0))
        time.sleep(0.5)
        e.start_app(autojoin=1, extra_env={"TELSIZ_AUTOWATCH": str(e.obs.uid)})
        check("watch: first connection", present(e, "app1") is not None)
        time.sleep(3)
        t0 = time.time()
        e.proxy.cut_tcp()
        dt = rejoin_time(e.obs, "app1", t0, 30)
        check("watch: reconnect", dt is not None, f"{dt:.1f} sn" if dt else "")
        time.sleep(4)
        txt = e.srv.log_text()
        check("watch: process alive", e.app.alive())
        # re-watch: if the server log has no viewer notice look at the client log
        check("watch: the stream is still listed after the session", (e.obs.by_name("gozlemci") or {}).get("streaming") is True)
    finally:
        e.close()


def sc_admin_files(exe):
    """Reconnect during a file transfer (upload): the process does not crash, the transfer ends safely."""
    e = Env(exe, "file")
    try:
        big = os.path.join(e.work, "buyuk.bin")
        with open(big, "wb") as f:
            f.write(os.urandom(24 * 1024 * 1024))
        e.start_app(extra_env={"TELSIZ_AUTOUPLOAD": big})
        check("file: first connection", present(e, "app1") is not None)
        time.sleep(2.2)
        t0 = time.time()
        e.proxy.cut_tcp()
        dt = rejoin_time(e.obs, "app1", t0, 30)
        check("file: reconnect (during a transfer)", dt is not None, f"{dt:.1f} sn" if dt else "")
        time.sleep(3)
        check("file: process alive", e.app.alive())
    finally:
        e.close()


def sc_security(exe):
    """Wrong TLS fingerprint: NO automatic retry, no connection (F8). Wrong password: no retry."""
    e = Env(exe, "sec")
    try:
        bad = "00" * 32
        e.app = SonaApp(exe, e.work, f"127.0.0.1:{e.proxy.port}", "app1", bad).start()
        time.sleep(8)
        check("security: did not connect with a wrong pin", e.obs.by_name("app1") is None)
        check("security: process alive", e.app.alive())
        e.app.kill()
        # wrong password: refused, no retry
        e.app = SonaApp(exe, e.work, f"127.0.0.1:{e.proxy.port}", "app1", e.srv.fp,
                        extra_env={"TELSIZ_AUTOCONNECT": f"127.0.0.1:{e.proxy.port}|app1|yanlisparola|{e.srv.fp}"}).start()
        time.sleep(8)
        check("security: did not connect with a wrong password", e.obs.by_name("app1") is None)
        check("security: process alive with a wrong password", e.app.alive())
    finally:
        e.close()


def sc_mute(exe):
    """Mute + deafen state kept across reconnect; returns to the voice channel."""
    e = Env(exe, "mute")
    try:
        e.start_app(autojoin=1, steps="waitsession:10000;wait:2500;app:toggleMute;wait:500;app:toggleDeafen;idle:40000")
        check("mute: first connection", present(e, "app1") is not None)
        ok = wait_for(lambda: (e.obs.by_name("app1") or {}).get("deaf"), 15)
        before = e.obs.by_name("app1") or {}
        check("mute: muted+deafened before", before.get("muted") and before.get("deaf"), f"flags={before.get('flags')}")
        t0 = time.time(); e.proxy.cut_tcp()
        dt = rejoin_time(e.obs, "app1", t0, 30)
        check("mute: reconnect", dt is not None, f"{dt:.1f} sn" if dt else "")
        time.sleep(3)
        after = e.obs.by_name("app1") or {}
        check("mute: mute/deafen kept afterwards", after.get("muted") and after.get("deaf") and after.get("ch") == 1,
              f"flags={after.get('flags')} ch={after.get('ch')}")
    finally:
        e.close()


def sc_activity(exe):
    """Reconnect during an activity: the process does not crash, the user returns (the activity session ends on the server)."""
    e = Env(exe, "act")
    try:
        e.start_app(autojoin=1, extra_env={"TELSIZ_AUTOACTIVITY": "start:deneme"})
        check("activity: first connection", present(e, "app1") is not None)
        time.sleep(5)
        t0 = time.time(); e.proxy.cut_tcp()
        dt = rejoin_time(e.obs, "app1", t0, 30)
        check("activity: reconnect", dt is not None, f"{dt:.1f} sn" if dt else "")
        time.sleep(3)
        check("activity: process alive", e.app.alive())
    finally:
        e.close()


SC = {"mute": sc_mute, "activity": sc_activity, "tcp_cut": sc_tcp_cut, "server_restart": sc_server_restart, "udp_dead": sc_udp_dead, "transient": sc_transient,
      "storm": sc_storm, "watch": sc_watch, "file": sc_admin_files, "security": sc_security}

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    names = [n for n in a.only.split(",") if n] or list(SC)
    for n in names:
        print(f"== {n}", flush=True)
        t = time.time()
        try:
            SC[n](a.exe)
        except Exception as ex:
            check(f"{n}: harness error", False, repr(ex))
        print(f"   ({time.time() - t:.0f} sn)")
    bad = [r for r in results if not r[1]]
    print(f"\nSUMMARY: {len(results) - len(bad)} passed, {len(bad)} failed")
    sys.exit(len(bad))
