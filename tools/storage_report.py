#!/usr/bin/env python3
"""Turns the bench-storage-linux.sh outputs (results-<set>-<backend>.jsonl) into a markdown table
with the file and sqlite backends side by side.  Use: python3 tools/storage_report.py <work_dir> [set ...]"""
import glob
import json
import os
import sys

work = sys.argv[1]
sets = sys.argv[2:] or ["kucuk", "orta", "buyuk"]
OPS = ["startup", "recent200", "page_head", "page_mid", "page_oldest", "dm_page_head", "dm_peers_heavy",
       "write_channel", "write_dm", "delete_message", "account_touch", "reads_save", "profile_save",
       "checkpoint_backlog", "write_with_ckpt500", "checkpoint_every500"]


def load(path):
    out = {}
    if not os.path.exists(path):
        return out
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if line.startswith("{"):
            try:
                j = json.loads(line)
                out[j["op"]] = j
            except Exception:
                pass
    return out


def us(v):
    if v >= 1000:
        return "%.2f ms" % (v / 1000)
    return "%.1f µs" % v


for st in sets:
    f, s = load(f"{work}/results-{st}-file.jsonl"), load(f"{work}/results-{st}-sqlite.jsonl")
    if not f and not s:
        continue
    print(f"\n### Set: {st}\n")
    print("| operation | file p50 | file p99 | sqlite p50 | sqlite p99 | p99 ratio (file/sqlite) |")
    print("|---|---|---|---|---|---|")
    for op in OPS:
        a, b = f.get(op), s.get(op)
        if not a and not b:
            continue
        ap50, ap99 = (us(a["p50_us"]), us(a["p99_us"])) if a else ("—", "—")
        bp50, bp99 = (us(b["p50_us"]), us(b["p99_us"])) if b else ("—", "—")
        ratio = "%.1f×" % (a["p99_us"] / b["p99_us"]) if a and b and b["p99_us"] else "—"
        print(f"| {op} | {ap50} | {ap99} | {bp50} | {bp99} | {ratio} |")
    for key, label in (("rss_after_startup_kb", "RSS after start (KB)"), ("disk_after_bytes", "disk (bayt)")):
        a, b = f.get(key), s.get(key)
        print(f"\n- {label}: file {a['value'] if a else '—'} / sqlite {b['value'] if b else '—'}")
    for key in ("totals",):
        a, b = f.get(key), s.get(key)
        if a and b:
            print(f"- CPU (user+system, s): file {a['cpu_user_s']+a['cpu_sys_s']:.2f} / sqlite {b['cpu_user_s']+b['cpu_sys_s']:.2f};"
                  f" peak RSS KB: {a['rss_peak_kb']} / {b['rss_peak_kb']}; bytes written: {a['io_write_b']} / {b['io_write_b']}")
    if "import_from_files" in s:
        print(f"- import (prototype, single transaction): {us(s['import_from_files']['p50_us'])}; peak RSS {s.get('import_rss_peak_kb', {}).get('value', '—')} KB")
    for k in ("checkpoint_backlog_info", "checkpoint_every500_info"):
        if k in s:
            print(f"- {k}: {json.dumps({x: y for x, y in s[k].items() if x not in ('backend', 'op')})}")
