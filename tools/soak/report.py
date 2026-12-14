#!/usr/bin/env python3
"""Soak run report (it. 17.3): runs/<id>/{state.json, telemetry.jsonl} -> report.md + report.html (inline SVG).

Runs independently (without Claude or the runner; also while the run goes on): python3 report.py <run_dir>
Atomic writes (tmp + os.replace). Charts: server RSS, CPU, loop p99, voice p99, voice loss, queue, fd/threads,
churn errors. RSS trend: least squares slope and standard error over samples after warm-up (first 20%).
"""
import html
import json
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as C  # noqa: E402

WARMUP = 0.2
MIN_JUDGE_S = 1200          # slope in a post warm-up window shorter than 20 min is informational only
SLOPE_FLOOR_MB_H = 2.0      # plan §6: threshold = max(2 MB/h, 3 × standard error of the slope)


def load_rows(run_dir):
    rows = []
    for fn in ("telemetry.jsonl.1", "telemetry.jsonl"):
        try:
            with open(os.path.join(run_dir, fn), encoding="utf-8", errors="replace") as f:
                for ln in f:
                    try:
                        rows.append(json.loads(ln))
                    except json.JSONDecodeError:
                        pass
        except OSError:
            pass
    rows.sort(key=lambda r: r.get("t", 0))
    return rows


def linfit(xs, ys):
    n = len(xs)
    if n < 3:
        return None
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    if sxx <= 0:
        return None
    b = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx
    a0 = my - b * mx
    res = sum((y - (a0 + b * x)) ** 2 for x, y in zip(xs, ys))
    se = math.sqrt(res / (n - 2) / sxx) if n > 2 else float("inf")
    return b, se


def rss_trend(rows, seg):
    pts = [(r["elapsed_s"], (r.get("server") or {}).get("rss_kb")) for r in rows if r.get("seg") == seg]
    pts = [(t, v / 1024) for t, v in pts if v]
    if len(pts) < 5:
        return None
    t_max = pts[-1][0]
    post = [(t, v) for t, v in pts if t >= t_max * WARMUP]
    fit = linfit([t / 3600 for t, _ in post], [v for _, v in post])
    if not fit:
        return None
    slope, se = fit
    span = post[-1][0] - post[0][0]
    limit = max(SLOPE_FLOOR_MB_H, 3 * se)
    return {"slope_mb_h": slope, "se_mb_h": se, "limit_mb_h": limit, "window_s": span, "judged": span >= MIN_JUDGE_S,
            "ok": slope <= limit, "first_mb": post[0][1], "last_mb": post[-1][1], "n": len(post)}


def series(rows, seg, fn):
    out = []
    for r in rows:
        if r.get("seg") != seg:
            continue
        try:
            v = fn(r)
        except (KeyError, TypeError):
            v = None
        if v is not None:
            out.append((r["elapsed_s"], float(v)))
    return out


def svg_chart(title, unit, lines, w=640, h=180):
    """lines: [(name, [(x_s, y)], color)]. Simple line chart, axis labels."""
    pts = [p for _, s, _ in lines for p in s]
    head = f'<figure><figcaption>{html.escape(title)} ({html.escape(unit)})</figcaption>'
    if not pts:
        return head + "<p class=empty>no data</p></figure>"
    x0, x1 = min(p[0] for p in pts), max(p[0] for p in pts)
    y0, y1 = 0.0, max(p[1] for p in pts)
    y1 = y1 * 1.1 if y1 > 0 else 1.0
    x1 = x1 if x1 > x0 else x0 + 1
    L, B = 56, 22

    def X(x):
        return L + (x - x0) / (x1 - x0) * (w - L - 8)

    def Y(y):
        return 8 + (1 - (y - y0) / (y1 - y0)) * (h - 8 - B)
    parts = [f'<svg viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" aria-label="{html.escape(title)}">']
    for i in range(5):
        yv = y0 + (y1 - y0) * i / 4
        parts.append(f'<line x1="{L}" x2="{w - 8}" y1="{Y(yv):.1f}" y2="{Y(yv):.1f}" class=grid />'
                     f'<text x="{L - 4}" y="{Y(yv) + 4:.1f}" text-anchor="end">{yv:.3g}</text>')
    span_h = (x1 - x0) / 3600
    for i in range(5):
        xv = x0 + (x1 - x0) * i / 4
        lab = f"{xv / 3600:.2f} sa" if span_h >= 2 else f"{xv / 60:.1f} dk"
        parts.append(f'<text x="{X(xv):.1f}" y="{h - 6}" text-anchor="middle">{lab}</text>')
    for name, s, color in lines:
        if not s:
            continue
        step = max(1, len(s) // 1500)
        d = " ".join(f"{X(x):.1f},{Y(y):.1f}" for x, y in s[::step])
        parts.append(f'<polyline fill="none" stroke="{color}" stroke-width="1.5" points="{d}"><title>{html.escape(name)}</title></polyline>')
    parts.append("</svg>")
    legend = " ".join(f'<span class=lg><i style="background:{c}"></i>{html.escape(n)}</span>' for n, _, c in lines)
    return head + "".join(parts) + f"<div>{legend}</div></figure>"


def fmt_dur(s):
    s = int(s)
    return f"{s // 3600} sa {s % 3600 // 60} dk {s % 60} sn"


def build(run_dir):
    st = json.load(open(os.path.join(run_dir, "state.json"), encoding="utf-8"))
    rows = load_rows(run_dir)
    p = st.get("params", {})
    segs = st.get("segments", [])
    for s in segs:
        if "end" not in s:
            s["_live_s"] = s.get("last_elapsed_s", 0)
    durs = [(s.get("end", s["start"] + s.get("_live_s", 0)) - s["start"]) for s in segs]
    longest = max(durs, default=0)
    status = st.get("status", "?")
    if status == "RUNNING":
        status_txt = "RUNNING (in progress; interim report)"
    elif status == "PASS" and len(segs) > 1:
        status_txt = "PASS (last segment) — the run was interrupted; NOT uninterrupted for the full duration"
    else:
        status_txt = status
    md = [f"# Soak raporu — {st.get('run_id')}", "",
          f"- **Durum:** {status_txt}" + (f" — {st.get('status_reason')}" if st.get("status_reason") else ""),
          f"- Kip: {p.get('mode')} · planlanan {fmt_dur(p.get('duration', 0))} · en uzun kesintisiz segment {fmt_dur(longest)}"
          f" · segment count {len(segs)}",
          f"- Environment: {st.get('env')} (SYNTHETIC load; not VPS capacity) · git {st.get('git_head')} · created {st.get('created')}",
          f"- Load: {p.get('users')} clients, {p.get('rooms')} rooms, {p.get('speakers')} speakers per room, video {p.get('video')}"
          f" × {p.get('viewers')} viewers, network {p.get('net')}, churn {p.get('churn_rate')}/s, chat {p.get('chat_rate')}/s,"
          f" files {'on' if p.get('files') else 'off'}, storage {p.get('storage')}",
          "", "## Segmentler", "", "| # | start | duration | state | idle fd before→after | threads | RSS slope |",
          "|---|---|---|---|---|---|---|"]
    for s, d in zip(segs, durs):
        ib, ia = s.get("idle_before") or {}, s.get("idle_after") or {}
        tr = s.get("rss_trend") or rss_trend(rows, s["n"])
        trs = "—" if not tr else (f"{tr['slope_mb_h']:+.2f} MB/h (threshold {tr['limit_mb_h']:.2f}"
                                  + (")" if tr["judged"] else "; window < 20 min: information only)"))
        md.append(f"| {s['n']} | {s.get('start_iso', '')} | {fmt_dur(d)} | {s.get('status', 'RUNNING')} | "
                  f"{ib.get('fds', '?')}→{ia.get('fds', '?')} | {ib.get('threads', '?')}→{ia.get('threads', '?')} | {trs} |")
    figs = []
    for s in segs:
        n = s["n"]
        sr = [r for r in rows if r.get("seg") == n]
        if not sr:
            continue
        lp = [x for x in (r.get("loop") for r in sr) if x]
        bench = [r["bench"] for r in sr if r.get("bench")]

        def mx(vals):
            vals = [v for v in vals if v is not None]
            return max(vals) if vals else None
        summ = {
            "server RSS max (MB)": mx(((r.get("server") or {}).get("rss_kb") or 0) / 1024 for r in sr),
            "server CPU max (%)": mx(r.get("server_cpu_pct") for r in sr),
            "loop p99 max (ms)": mx(x["p99"] / 1000 for x in lp),
            "loop max (ms)": mx(x["max"] / 1000 for x in lp),
            "audio p99 max (ms)": mx(b["voice_p99_ms"] for b in bench),
            "audio loss worst window (%)": mx(b["voice_loss"] for b in bench),
            "Pong p99 max (ms)": mx(b["pong_p99_ms"] for b in bench),
            "UDP rx queue max (B)": mx(r["net"]["udp_rx"] for r in sr),
            "TCP tx queue max (B)": mx(r["net"]["tcp_tx"] for r in sr),
            "free RAM min (MB)": min((r.get("mem_avail_mb", 0) for r in sr), default=None),
        }
        fin = (s.get("finals") or {}).get("bench") or {}
        md += ["", f"## Segment {n} — summary", "", "| metric | value |", "|---|---|"]
        md += [f"| {k} | {'—' if v is None else f'{v:.2f}'} |" for k, v in summ.items()]
        if fin.get("voice"):
            md.append(f"| audio total: expected / received / lost | {fin['voice']['expected']} / {fin['voice']['recv']} /"
                      f"%{fin['voice']['loss_pct']:.3f} |")
        w = (s.get("finals") or {}).get("churn")
        if w:
            cnt = w.get("count", {})
            md.append(f"| churn: cycles / errors / uploads / cancels | {cnt.get('cycles', 0)} / {cnt.get('err', 0)} /"
                      f"{cnt.get('upload_ok', 0)} / {cnt.get('upload_cancel', 0)} |")
        lg = s.get("log") or {}
        if lg.get("sql"):
            md.append(f"| sqlite WAL / checkpoint / failed | {lg['sql'].get('wal_kb')} KB / {lg['sql'].get('checkpoints')} /"
                      f"{lg['sql'].get('ckpt_fail')} |")
        figs.append(f"<h2>Segment {n}</h2>")
        figs.append(svg_chart("Sunucu RSS / HWM", "MB", [
            ("RSS", series(rows, n, lambda r: r["server"]["rss_kb"] / 1024), "#3b6fd4"),
            ("HWM", series(rows, n, lambda r: r["server"]["hwm_kb"] / 1024), "#9aa7bd")]))
        figs.append(svg_chart("Server CPU (single core %)", "%", [("CPU", series(rows, n, lambda r: r["server_cpu_pct"]), "#d4793b")]))
        figs.append(svg_chart("Event loop delay", "ms", [
            ("p99", series(rows, n, lambda r: r["loop"]["p99"] / 1000), "#3b6fd4"),
            ("maks", series(rows, n, lambda r: r["loop"]["max"] / 1000), "#c94b4b")]))
        figs.append(svg_chart("Audio end to end p99 / Pong p99", "ms", [
            ("ses p99", series(rows, n, lambda r: r["bench"]["voice_p99_ms"]), "#3b6fd4"),
            ("Pong p99", series(rows, n, lambda r: r["bench"]["pong_p99_ms"]), "#4b9a5a")]))
        figs.append(svg_chart("Loss (window)", "%", [
            ("ses", series(rows, n, lambda r: r["bench"]["voice_loss"]), "#3b6fd4"),
            ("video", series(rows, n, lambda r: r["bench"]["video_loss"]), "#d4793b")]))
        figs.append(svg_chart("Kuyruklar", "KB", [
            ("UDP rx", series(rows, n, lambda r: r["net"]["udp_rx"] / 1024), "#3b6fd4"),
            ("TCP tx", series(rows, n, lambda r: r["net"]["tcp_tx"] / 1024), "#d4793b")]))
        figs.append(svg_chart("fd / threads / sockets", "count", [
            ("fd", series(rows, n, lambda r: r["server"]["fds"]), "#3b6fd4"),
            ("threads", series(rows, n, lambda r: r["server"]["threads"]), "#d4793b"),
            ("soket", series(rows, n, lambda r: r["server"]["sockets"]), "#4b9a5a")]))
        figs.append(svg_chart("Churn worker (window)", "count", [
            ("cycles", series(rows, n, lambda r: r["workers"]["churn"]["count"].get("cycles", 0)), "#3b6fd4"),
            ("error", series(rows, n, lambda r: r["workers"]["churn"]["count"].get("err", 0)), "#c94b4b")]))
    md += ["", "## Criteria", "",
           "Crashes 0 · DEADLOCK_SUSPECT 0 · idle fd/threads start ±2 · RSS slope ≤ max(2 MB/h, 3σ) (warm-up first 20%;"
           "information only if the window is shorter than 20 min) · audio loss on a normal network ≤ 1% and 0 rate limiting · audio p99 ≤ 50 ms"
           "(+ artificial delay/jitter) · 0 churn errors · 0 orphan processes. INTERRUPTED is never PASS.",
           "", f"_Report produced: {time.strftime('%Y-%m-%d %H:%M:%S')} · telemetry rows {len(rows)}_", ""]
    md_text = "\n".join(md)
    css = ("body{font:14px system-ui,sans-serif;max-width:980px;margin:24px auto;padding:0 16px;color:#1d2330}"
           "table{border-collapse:collapse}td,th{border:1px solid #cfd6e3;padding:3px 8px;text-align:left}"
           "figure{margin:14px 0}figcaption{font-weight:600;margin-bottom:4px}svg text{font-size:10px;fill:#5a6478}"
           ".grid{stroke:#e3e8f0}.lg{margin-right:12px}.lg i{display:inline-block;width:10px;height:10px;margin-right:4px}"
           ".empty{color:#8a93a6}")
    body = md_to_html(md_text)
    html_text = (f"<!DOCTYPE html><html lang=tr><head><meta charset=utf-8><title>Soak {html.escape(st.get('run_id', ''))}</title>"
                 f"<style>{css}</style></head><body>{body}{''.join(figs)}</body></html>")
    md_path, html_path = os.path.join(run_dir, "report.md"), os.path.join(run_dir, "report.html")
    C.atomic_write(md_path, md_text)
    C.atomic_write(html_path, html_text)
    return md_path, html_path


def md_to_html(md):
    """The subset only this report uses: heading, item, table, paragraph."""
    out, table = [], []

    def inline(t):
        t = html.escape(t)
        while "**" in t:
            t = t.replace("**", "<b>", 1).replace("**", "</b>", 1)
        return t

    def flush():
        if table:
            out.append("<table>" + "".join(
                "<tr>" + "".join(f"<{'th' if i == 0 else 'td'}>{inline(c.strip())}</{'th' if i == 0 else 'td'}>"
                                 for c in r.strip("|").split("|")) + "</tr>"
                for i, r in enumerate(table) if not set(r.replace("|", "").strip()) <= {"-"}) + "</table>")
            table.clear()
    for ln in md.split("\n"):
        if ln.startswith("|"):
            table.append(ln)
            continue
        flush()
        if ln.startswith("# "):
            out.append(f"<h1>{inline(ln[2:])}</h1>")
        elif ln.startswith("## "):
            out.append(f"<h2>{inline(ln[3:])}</h2>")
        elif ln.startswith("- "):
            out.append(f"<li>{inline(ln[2:])}</li>")
        elif ln.strip():
            out.append(f"<p>{inline(ln.strip('_'))}</p>")
    flush()
    return "\n".join(out)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: report.py <run_folder>")
    for pth in build(sys.argv[1]):
        print(pth)
