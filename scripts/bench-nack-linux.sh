#!/usr/bin/env bash
# =============================================================================
#  NACK / retransmission (RTX) load and abuse measurement (Linux, isolated, local)
#    bash scripts/bench-nack-linux.sh <source_dir> <label> [output.jsonl]
#  Run the same script on the baseline (it15-base worktree) and the new tree and compare. The tools/sfu_bench source
#  can be pinned with SONA_BENCH_TOOL (to produce the same load on both trees).
#  Measures: server CPU%, voice loss/p99 (does a NACK flood hurt voice latency), RTX packets sent.
# =============================================================================
set -uo pipefail
SRC="${1:?kaynak dizini}"; TAG="${2:?etiket}"
WORK="${SONA_BENCH_WORK:-$HOME/.cache/sona-nack}"
OUT="${3:-$WORK/nack-$TAG.jsonl}"
PORT=17891
DUR="${SONA_BENCH_DURATION:-10}"
TOOL="${SONA_BENCH_TOOL:-$SRC}"
mkdir -p "$WORK"
cmake -S "$SRC/server" -B "$WORK/build-$TAG" -G Ninja -DCMAKE_BUILD_TYPE=Release >"$WORK/cmake-$TAG.log" 2>&1 || { tail -20 "$WORK/cmake-$TAG.log"; exit 1; }
cmake --build "$WORK/build-$TAG" --parallel >"$WORK/build-$TAG.log" 2>&1 || { tail -20 "$WORK/build-$TAG.log"; echo "server build failed"; exit 1; }
g++ -O2 -std=c++20 -I "$TOOL/common" "$TOOL/tools/sfu_bench.cpp" "$TOOL/common/crypto/AeadOpenSsl.cpp" -lssl -lcrypto -lpthread -o "$WORK/sfu_bench" || exit 1
BIN="$WORK/build-$TAG/telsiz-server"
: > "$OUT"

run_case() {
    local name="$1"; shift
    local data="$WORK/data-$TAG" conf="$WORK/server-$TAG.conf"
    rm -rf "$data"; mkdir -p "$data"
    cat > "$conf" <<EOF
server_name = Bench
port = $PORT
bind = 127.0.0.1
password = testpass
max_users = 128
history_size = 50
data_dir = $data
channels = genel
stats_interval = 1
EOF
    [ -f "$WORK/tls.crt" ] || "$BIN" -c "$conf" --gen-cert >/dev/null || exit 1
    "$BIN" -c "$conf" >"$WORK/log-$TAG-$name.txt" 2>&1 &
    local pid=$!
    sleep 0.5
    local res
    res=$("$WORK/sfu_bench" --secure 1 --port $PORT --duration "$DUR" --server-pid $pid "$@")
    sleep 1.5
    kill $pid; wait $pid 2>/dev/null
    python3 - "$name" "$res" "$WORK/log-$TAG-$name.txt" >>"$OUT" <<'PY'
import json, re, sys
name, res, log = sys.argv[1:]
d = json.loads(res)
rtx = 0; budget = 0
for l in open(log, encoding="utf-8", errors="replace"):
    m = re.search(r"retransmits (\d+)", l)
    if m: rtx += int(m.group(1))
    m = re.search(r"RTX budget refusals (\d+)", l)
    if m: budget = max(budget, int(m.group(1)))
d.update({"case": name, "rtx_sent_total": rtx, "rtx_budget_rejected": budget})
print(json.dumps(d, ensure_ascii=False))
PY
}

V=(--clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 4677)
run_case "4k60-nack0"      "${V[@]}"
run_case "4k60-nack500"    "${V[@]}" --nack-pps 500
run_case "4k60-nack3000"   "${V[@]}" --nack-pps 3000
run_case "4k60-nack8000"   "${V[@]}" --nack-pps 8000
run_case "4k60-nack30000"  "${V[@]}" --nack-pps 30000
run_case "25subs-nack20000" --clients 26 --speakers 3 --video-subs 25 --stream-audio 1 --video-fps 60 --video-pps 4677 --nack-pps 20000

python3 - "$OUT" "$TAG" <<'PY'
import json, sys
print(f"\n[{sys.argv[2]}] {'scenario':<18}{'cpu%':>6}{'voiceloss%':>11}{'vc p99us':>10}{'videoloss%':>13}{'RTX sent':>10}{'budg.rej':>10}")
for l in open(sys.argv[1]):
    r = json.loads(l); v, vi = r["voice"], r["video"]
    print(f"      {r['case']:<18}{r['server']['cpu_pct']:>6.1f}{v['loss_pct']:>11.2f}{v['p99_us']:>10}{vi['loss_pct']:>13.2f}{r['rtx_sent_total']:>10}{r['rtx_budget_rejected']:>10}")
PY
