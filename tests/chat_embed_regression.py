#!/usr/bin/env python3
"""
Chat + link preview (embed) regression test (iteration 15.2.1) — real application binary, without opening a window.

  python tests/chat_embed_regression.py --exe C:/telsiz-build/client/Sona.exe [--history 1000] [--cold]

QT_QPA_PLATFORM=offscreen + software scene graph, isolated profile (TELSIZ_PROFILE_DIR), null audio.
With tools/ui_synth_server.py --links K every Kth message carries a YouTube link. Preview data does NOT come FROM THE NETWORK:
TELSIZ_LINKPREVIEW_OFFLINE=1 refuses all HTTP requests; cards come from L2 disk records written into the profile's cache folder
beforehand (meta/<sha1>.json + <sha1>.jpg) — so the real disk cache path is tested.
--cold: the cache is not seeded (cards skeleton → fallback/empty; there must still be no overlap).

Scenario and checks (real ChatView delegates, geometryReport()):
  open     : at the end on opening; visible delegates do not overlap, the card does not leave the delegate; button hidden
  browse1/2: the user scrolled up → history mode, button visible; while new messages arrive and cards load
             the anchor message stays at the same place on screen (±2 px)
  jump1/2  : "go to newest messages" → the real end (±2 px), button hidden; a second click does not move up
  end      : still at the end after the flow finishes
  switch   : change room and come back → at the end, no overlap
Also: no QML error/warning (binding loop included) in the log, the process exits with 0.
Measurement (report): time to the chat_filled mark, card count, frame times in the scroll phase.
"""
import argparse, hashlib, io, json, os, re, shutil, socket, struct, subprocess, sys, tempfile, time, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
BAD = re.compile(r"Binding loop|TypeError|ReferenceError|Cannot read propert|is not a function|is not defined|"
                 r"Component is not ready|Unable to assign|Cannot assign|QQmlComponent|Invalid property|"
                 r"non-existent property|Error:", re.I)
IGNORE = re.compile(r"offscreen|This plugin does not support|propagateSizeHints|QFont::|fontconfig|"
                    r"Could not find the Qt platform plugin|QWindowsContext|DirectWrite", re.I)

SCENARIO = ("waitsession:20000;wait:3000;chatgeom:open;"
            "chatup:2500;wait:400;chatgeom:browse1;wait:2500;chatgeom:browse2;"
            "chat:scrollToEnd;wait:1200;chatgeom:jump1;chat:scrollToEnd;wait:600;chatgeom:jump2;"
            "wait:5000;chatgeom:end;"
            "scroll:1;wait:800;chat:scrollToEnd;wait:800;chatgeom:afterscroll;"
            "select:1;wait:1500;select:0;wait:2500;chatgeom:switch;"
            # 15.2.2: sidebar DM section, wheel acceleration (fast/slow notch, touchpad pixelDelta)
            "geom:channelSidebar:side;"
            "wheel:6:40:notch:fast;wait:700;wheel:3:450:notch:slow;wait:700;wheel:6:40:pixel:touch;wait:300;chatgeom:wheeled;"
            "chat:scrollToEnd;wait:800;chatgeom:afterwheel;quit")


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def link_id(n):
    return ("synth" + f"{n:06d}")[:11]


def thumb_bytes(n):
    """320x180 thumbnail; JPEG if PIL is present, else PNG (Qt recognises it by content)."""
    rgb = ((n * 37) % 256, (n * 91) % 256, (n * 53) % 256)
    try:
        from PIL import Image
        b = io.BytesIO(); Image.new("RGB", (320, 180), rgb).save(b, "JPEG", quality=70); return b.getvalue()
    except ImportError:
        raw = b"".join(b"\x00" + bytes(rgb) * 320 for _ in range(180))
        def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 320, 180, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def seed_cache(cache, max_id, every):
    """Cache records in the PreviewService L2 disk format (v=1)."""
    os.makedirs(os.path.join(cache, "meta"), exist_ok=True)
    now = int(time.time() * 1000)
    n = 0
    for mid in range(every, max_id + 1, every):
        url = "https://www.youtube.com/watch?v=" + link_id(mid)
        img = f"https://i.ytimg.com/vi/{link_id(mid)}/hqdefault.jpg"
        rec = {"v": 1, "url": url, "platform": "youtube", "kind": "video", "site": "YouTube", "title": f"Sentetik video {mid}",
               "subtitle": "Sentetik kanal", "description": "", "price": "", "badge": "", "link": url, "imageUrl": img,
               "fallback": False, "imageW": 320, "imageH": 180, "savedAt": now, "ttl": 24 * 3600 * 1000}
        with open(os.path.join(cache, "meta", hashlib.sha1(url.encode()).hexdigest() + ".json"), "w", encoding="utf-8") as f:
            json.dump(rec, f)
        with open(os.path.join(cache, hashlib.sha1(img.encode()).hexdigest() + ".jpg"), "wb") as f:
            f.write(thumb_bytes(mid))
        n += 1
    return n


DMS = 12


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.environ.get("SONA_EXE", "C:/telsiz-build/client/Sona.exe"))
    ap.add_argument("--history", type=int, default=1000)
    ap.add_argument("--links", type=int, default=4, help="every Kth message is a link")
    ap.add_argument("--cold", action="store_true", help="cache seeding")
    ap.add_argument("--keep", action="store_true", help="do not delete the work folder")
    ap.add_argument("--dms", type=int, default=DMS, help="number of DM peers (sidebar DM section)")
    a = ap.parse_args()
    if not os.path.exists(a.exe):
        print("binary not found:", a.exe); return 2
    work = tempfile.mkdtemp(prefix="sona-embed-")
    os.makedirs(os.path.join(work, "Telsiz"))
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
        f.write("[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\nlinkPreviews=true\n")
    channels = 4
    seeded = 0 if a.cold else seed_cache(os.path.join(work, "cache", "linkpreviews"), a.history + 20 * channels + 200, a.links)
    metrics = os.path.join(work, "metrics.jsonl")
    port = free_port()
    # flow: new messages arrive while the user is up (browse) and after "go"
    srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                            "--channels", str(channels), "--users", "20", "--history", str(a.history), "--links", str(a.links),
                            "--flood", "3", "--at", "4", "--dur", "8", "--dms", str(a.dms), "--base-time", "1765000000000"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    time.sleep(0.6)
    env = dict(os.environ)
    env.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
                "QT_FORCE_STDERR_LOGGING": "1", "TELSIZ_UI_METRICS": metrics, "TELSIZ_UI_METRICS_OBJ": "0",
                "TELSIZ_LINKPREVIEW_OFFLINE": "1",
                "TELSIZ_UI_BENCH": SCENARIO, "TELSIZ_AUTOCONNECT": f"127.0.0.1:{port}|embedtest|test|legacy"})
    fails = []
    try:
        p = subprocess.run([a.exe], env=env, capture_output=True, timeout=180)
        log = (p.stdout + p.stderr).decode("utf-8", "replace")
        rc = p.returncode
    except subprocess.TimeoutExpired as e:
        log = ((e.stdout or b"") + (e.stderr or b"")).decode("utf-8", "replace")
        rc = "timeout"
    finally:
        srv.kill()
    if rc != 0:
        fails.append(f"exit code {rc}")
        for l in log.splitlines()[-25:]: print("  log:", l)
    bad = [l for l in log.splitlines() if BAD.search(l) and not IGNORE.search(l)]
    for l in bad[:20]: print("  QML:", l)
    if bad: fails.append(f"{len(bad)} QML error/warning lines")
    rec = []
    if os.path.exists(metrics):
        for line in open(metrics, encoding="utf-8"):
            try: rec.append(json.loads(line))
            except ValueError: pass
    errs = [r["msg"] for r in rec if r.get("type") == "error"]
    if errs: fails.append("scenario error:" + "; ".join(errs))
    g = {r["label"]: r for r in rec if r.get("type") == "chatgeom"}
    marks = {r["name"]: r["t"] for r in rec if r.get("type") == "mark"}

    def show(k):
        r = g.get(k)
        if r: print(f"  {k:12s} n={r['count']} visible={r['visible']} cards={r['cards']} (with image {r['cardsWithImage']})"
                    f"overlaps={r['overlaps']} overflow={r['overflows']} follow={r['follow']} toEnd={r['distToEnd']}"
                    f"button={r['jumpVisible']} anchorScreen={r.get('anchorScreen')}")
    for k in ("open", "browse1", "browse2", "jump1", "jump2", "end", "afterscroll", "switch"): show(k)

    def need(k):
        if k not in g: fails.append(f"no report: {k}"); return None
        return g[k]
    for k in ("open", "browse1", "browse2", "jump1", "jump2", "end", "afterscroll", "switch"):
        r = need(k)
        if not r: continue
        if r["overlaps"]: fails.append(f"{k}: {r['overlaps']} delegates overlap")
        if r["overflows"]: fails.append(f"{k}: {r['overflows']} cards overflow their delegate")
        if r["visible"] == 0: fails.append(f"{k}: no visible delegate")
    for k in ("open", "jump1", "jump2", "end", "afterscroll", "switch"):
        r = g.get(k)
        if not r: continue
        if not r["follow"]: fails.append(f"{k}: not in follow mode")
        if abs(r["distToEnd"]) > 2: fails.append(f"{k}: distance to the end {r['distToEnd']} px (≤2 expected)")
        if r["jumpVisible"]: fails.append(f"{k}: the jump-to-newest button is visible")
    for k in ("browse1", "browse2"):
        r = g.get(k)
        if not r: continue
        if r["follow"]: fails.append(f"{k}: follow mode while the user is scrolled up")
        if not r["jumpVisible"]: fails.append(f"{k}: the button is not visible")
    b1, b2 = g.get("browse1"), g.get("browse2")
    if b1 and b2:
        if b1["anchorId"] != b2["anchorId"]: fails.append(f"anchor changed: {b1['anchorId']} -> {b2['anchorId']}")
        elif b1.get("anchorScreen") is None or b2.get("anchorScreen") is None: fails.append("the anchor is not on screen")
        elif abs(b1["anchorScreen"] - b2["anchorScreen"]) > 2:
            fails.append(f"anchor moved: {b1['anchorScreen']} -> {b2['anchorScreen']} px")
    # --- 15.2.2: card layout and cursor
    o = g.get("open")
    if o and o["cards"]:
        print(f"  cards: wide={o['wideCards']} pointer={o['pointerCards']} widest={o['cardMaxW']} list={o['listW']}")
        if o["pointerCards"] < o["cards"]: fails.append(f"clickable card without a pointing hand cursor: {o['pointerCards']}/{o['cards']}")
        if o["cardMaxW"] > min(700, o["listW"]): fails.append(f"card width {o['cardMaxW']} (≤ min(700, list {o['listW']}))")
        if o["listW"] >= 700 and not a.cold and o["wideCards"] == 0: fails.append("no horizontal card layout in a wide window")
    # --- 15.2.2: sidebar (rooms on top, DM below, no overflow/overlap)
    sg = [r for r in rec if r.get("type") == "geom" and r.get("label") == "side"]
    if not sg or not sg[0].get("found"): fails.append("no sidebar report")
    else:
        sd = sg[0]
        print(f"  sidebar: height={sd['height']} rooms y={sd['listY']} h={sd['listH']} ({sd['rooms']}) dm y={sd['dmY']} h={sd['dmH']}"
              f"({sd['dmCount']}, scrollable={sd['dmScrollable']}) userPanel y={sd['userY']}")
        if sd["dmVisible"] != (a.dms > 0): fails.append(f"wrong DM section visibility: {sd['dmVisible']}")
        if a.dms and sd["dmY"] < sd["listY"] + sd["listH"] - 1: fails.append("the DM section is above/overlaps the room list")
        if sd["dmY"] + sd["dmH"] > sd["userY"] + 1: fails.append("the DM section overlaps the user panel")
        if sd["dmH"] > sd["height"] * 0.4 + 1: fails.append(f"the DM section is too tall: {sd['dmH']}")
        if sd["dmCount"] != a.dms: fails.append(f"DM count {sd['dmCount']} (expected {a.dms})")
        if sd["dmCount"] * 38 > sd["dmH"] and not sd["dmScrollable"]: fails.append("the DM list overflows but cannot be scrolled")
    # --- 15.2.2: wheel (acceleration only on consecutive notches; slow notch and touchpad constant)
    wh = {r["label"]: r["dys"] for r in rec if r.get("type") == "wheel"}
    for k in ("fast", "slow", "touch"):
        if k not in wh: fails.append(f"no wheel report: {k}")
    if all(k in wh for k in ("fast", "slow", "touch")):
        f, sl, t = wh["fast"], wh["slow"], wh["touch"]
        print(f"  wheel: fast={f} slow={sl} touch={t}")
        if not (60 <= f[0] <= 140): fails.append(f"first notch {f[0]} px (60–140 expected)")
        if f[-1] < f[0] * 1.6: fails.append(f"no acceleration on consecutive notches: {f[0]} -> {f[-1]}")
        if max(f) > f[0] * 2.6 + 1: fails.append(f"acceleration limit exceeded: {max(f)}")
        if max(sl) > min(sl) * 1.05 + 1 or abs(sl[0] - f[0]) > 1: fails.append(f"acceleration/no reset on slow notches: {sl}")
        # Qt Flickable swallows the first few small touchpad steps as a threshold; after that 1:1 with pixelDelta and constant
        tn = [v for v in t if v > 0]
        if len(tn) < 3 or max(tn) > 24 * 1.25 or min(tn) < 24 * 0.75: fails.append(f"touchpad accelerated or not working: {t}")
    w1, w2 = g.get("wheeled"), g.get("afterwheel")
    if w1 and (w1["follow"] or not w1["jumpVisible"]): fails.append("scrolling up with the wheel did not leave follow mode / no button")
    if w2 and (not w2["follow"] or abs(w2["distToEnd"]) > 2): fails.append("jump after wheel did not reach the end")
    # --- 15.2.2: a single Admin Panel button (duplicate entry points removed)
    for fn in os.listdir(os.path.join(ROOT, "client", "qml")):
        if fn.endswith(".qml") and "Admin Paneline Git" in open(os.path.join(ROOT, "client", "qml", fn), encoding="utf-8").read():
            fails.append(f"duplicate admin panel button: {fn}")
    j1, j2 = g.get("jump1"), g.get("jump2")
    if not a.cold:
        o = g.get("open")
        if o and o["cards"] == 0: fails.append("no visible link card at start (seeded cache)")
        if o and o["cardsWithImage"] < o["cards"]: fails.append(f"card without image at start: {o['cardsWithImage']}/{o['cards']}")
    phases = [r for r in rec if r.get("type") == "phase" and r.get("name") == "scroll"]
    t_open = marks.get("chat_filled")
    print(f"  seeded records={seeded}, chat_filled={t_open} ms")
    for ph in phases:
        keys = [k for k in ("frames", "fps", "int_p50", "int_p95", "int_p99", "busy_max", "dropped", "render_p95") if k in ph]
        print("  scroll phase:" + ", ".join(f"{k}={ph[k]}" for k in keys))
    if a.keep: print("  folder:", work)
    else: shutil.rmtree(work, ignore_errors=True)
    if fails:
        print("FAILED:", " | ".join(fails)); return 1
    print("CHAT/EMBED REGRESSION TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
