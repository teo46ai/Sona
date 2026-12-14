#!/usr/bin/env bash
# =============================================================================
#  Storage backend comparison under media load (iteration 13, gate G4) — SYNTHETIC data, local, isolated
#    bash scripts/bench-storage-media-linux.sh [source_dir]
#  Each scenario: clean data directory + seed with storage_gen (hot room) -> (--migrate-sqlite if sqlite) -> server
#  (SONA_LOOP_PROBE=1) -> tools/sfu_bench media load + chat/history/DM load. Output: JSONL + summary table.
#  Env: SONA_MEDIA_SET (default 100,25,100000), SONA_MEDIA_BACKENDS ("file sqlite"), SONA_BENCH_DURATION (8)
# =============================================================================
set -uo pipefail
SRC="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
WORK="${SONA_STORAGE_WORK:-$HOME/.cache/sona-storage}"
SET="${SONA_MEDIA_SET:-100,25,100000}"
BACKENDS="${SONA_MEDIA_BACKENDS:-file sqlite}"
DUR="${SONA_BENCH_DURATION:-8}"
PORT=17895
CASES="${SONA_MEDIA_CASES:-.}"   # regex: only matching scenarios (for a short run)
OUT="$WORK/media-$(date +%Y%m%d-%H%M%S).jsonl"
mkdir -p "$WORK"
cmake -S "$SRC/server" -B "$WORK/build-sql" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSONA_SQLITE=ON >"$WORK/cmake.log" 2>&1 || { tail -20 "$WORK/cmake.log"; exit 1; }
cmake --build "$WORK/build-sql" --parallel >/dev/null 2>&1 || { echo "server build failed"; exit 1; }
g++ -O2 -std=c++20 -I "$SRC/common" "$SRC/tools/sfu_bench.cpp" -o "$WORK/sfu_bench" || { echo "sfu_bench derlenemedi"; exit 1; }
BIN="$WORK/build-sql/telsiz-server"
: > "$OUT"

# the seed is generated once, copied for every run (same bytes)
SEED="$WORK/media-seed"
rm -rf "$SEED"; python3 "$SRC/tools/storage_gen.py" "$SEED" "$SET" --hot 0.6 --dm 0.2 >/dev/null || exit 1
HOT=$(python3 -c "import json;m=json.load(open('$SEED/manifest.json'));print(m['hot_room'])")
MAXID=$(python3 -c "import json;m=json.load(open('$SEED/manifest.json'));print(m['messages'])")

run_case() {   # backend, name, sfu_bench arguments...
    local be="$1" name="$2"; shift 2
    [[ "$name" =~ $CASES ]] || return 0
    local data="$WORK/media-data" conf="$WORK/media.conf"
    rm -rf "$data"; cp -r "$SEED" "$data"
    local storage=""
    [ "$be" = sqlite ] && storage="storage = sqlite"
    cat > "$conf" <<CONF
server_name = Bench
port = $PORT
bind = 127.0.0.1
password = testpass
max_users = 128
history_size = 100
data_dir = $data
channels = genel
stats_interval = 1
$storage
CONF
    if [ "$be" = sqlite ]; then "$BIN" -c "$conf" --migrate-sqlite >"$WORK/media-migrate.log" 2>&1 || { echo "migration failed"; cat "$WORK/media-migrate.log"; exit 1; }; fi
    SONA_LOOP_PROBE=1 "$BIN" -c "$conf" >"$WORK/media-$be-$name.log" 2>&1 &
    local pid=$!
    sleep 1
    local res
    res=$("$WORK/sfu_bench" --port $PORT --duration "$DUR" --server-pid $pid --room "$HOT" --hist-max-id "$MAXID" "$@")
    kill $pid; wait $pid 2>/dev/null
    python3 - "$be" "$name" "$res" "$WORK/media-$be-$name.log" >>"$OUT" <<'PY'
import json, re, sys
be, name, res, log = sys.argv[1:]
d = json.loads(res)
p99 = mx = p999 = 0
ck = ckmax = ckfail = wfail = walmax = 0
pauses = []
for l in open(log, encoding="utf-8", errors="replace"):
    m = re.search(r"loop latency \(µs\): samples (\d+) p50 (\d+) p99 (\d+) p99\.9 (\d+) max (\d+)", l)
    if m: p99 = max(p99, int(m[3])); p999 = max(p999, int(m[4])); mx = max(mx, int(m[5]))
    m = re.search(r"storage \(sqlite\): WAL (\d+) KB \(peak (\d+) KB\), checkpoints (\d+) \(failed (\d+)\), max (\d+) µs.*write errors (\d+)", l)
    if m: walmax = max(walmax, int(m[2])); ck = int(m[3]); ckfail = int(m[4]); ckmax = max(ckmax, int(m[5])); wfail = int(m[6])
    m = re.search(r"checkpoint #(\d+): (\d+) µs \(WAL (\d+) KB\)", l)
    if m: pauses.append(int(m[2]))
d.update({"backend": be, "case": name, "loop_p99_us": p99, "loop_p999_us": p999, "loop_max_us": mx,
          "checkpoints": ck, "checkpoint_fail": ckfail, "checkpoint_max_us": ckmax, "checkpoint_pauses_us": pauses, "wal_max_kb": walmax, "write_fail": wfail})
print(json.dumps(d, ensure_ascii=False))
PY
}

for be in $BACKENDS; do
    # base: no chat load; yuk: chat 10/s + history 5/s + DM list 2/s; storm: chat 200/s (forces checkpoints)
    run_case $be voice25-base      --clients 25 --speakers 3
    run_case $be voice25-load      --clients 25 --speakers 3 --chat-rate 10 --hist-rate 5 --dm-rate 2
    run_case $be 1080p60-base      --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 1169
    run_case $be 1080p60-load      --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 1169 --chat-rate 10 --hist-rate 5 --dm-rate 2
    run_case $be 4k60-25subs-base  --clients 26 --speakers 3 --video-subs 25 --stream-audio 1 --video-fps 60 --video-pps 4677
    run_case $be 4k60-25subs-load  --clients 26 --speakers 3 --video-subs 25 --stream-audio 1 --video-fps 60 --video-pps 4677 --chat-rate 10 --hist-rate 5 --dm-rate 2
    run_case $be 4k60-25subs-storm --clients 26 --speakers 3 --video-subs 25 --stream-audio 1 --video-fps 60 --video-pps 4677 --chat-rate 200 --hist-rate 20 --dm-rate 10
done

python3 - "$OUT" <<'PY'
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1])]
print(f"\n{'backend':<8}{'scenario':<20}{'cpu%':>6}{'voiceloss%':>11}{'vc p99':>9}{'videoloss%':>13}{'video p99':>10}"
      f"{'loop p99':>10}{'p99.9':>8}{'max':>9}{'ckpt':>6}{'ckmax µs':>9}{'wr.err':>9}{'chat/hist/dm':>14}")
for r in rows:
    v, vi, s = r["voice"], r["video"], r["sent"]
    print(f"{r['backend']:<8}{r['case']:<20}{r['server']['cpu_pct']:>6.1f}{v['loss_pct']:>11.2f}{v['p99_us']:>9}{vi['loss_pct']:>13.2f}"
          f"{vi['p99_us']:>10}{r['loop_p99_us']:>10}{r['loop_p999_us']:>8}{r['loop_max_us']:>9}{r['checkpoints']:>6}{r['checkpoint_max_us']:>9}"
          f"{r['write_fail']:>9}{s['chat']:>6}/{s['history']}/{s['dm_list']}")
print("\nResult file:", sys.argv[1])
PY
