#!/usr/bin/env bash
# =============================================================================
#  Sona SFU benchmark (Linux, isolated, local) — single command
#    bash scripts/bench-server-linux.sh [source_dir] [output.jsonl]
#
#  For each scenario the server is restarted with a clean data directory; tools/sfu_bench
#  produces synthetic load (real protocol frames and packet sizes, no encoder).
#  At the end of a scenario clients close and the server's RSS/fd count is measured for cleanup.
#  Results are written as JSONL and a summary table is printed. If regression thresholds are exceeded
#  the exit code is non zero (false positive rate limiting, voice loss, leak).
# =============================================================================
set -uo pipefail

SRC="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
WORK="${SONA_BENCH_WORK:-$HOME/.cache/sona-bench}"
OUT="${2:-$WORK/bench-$(date +%Y%m%d-%H%M%S).jsonl}"
PORT=17890
DUR="${SONA_BENCH_DURATION:-8}"
FAIL=0
mkdir -p "$WORK"

cmake -S "$SRC/server" -B "$WORK/build-release" -G Ninja -DCMAKE_BUILD_TYPE=Release ${SONA_BENCH_CMAKE:-} >"$WORK/cmake.log" 2>&1 || { tail -20 "$WORK/cmake.log"; exit 1; }
cmake --build "$WORK/build-release" --parallel >/dev/null 2>&1 || { echo "server build failed"; exit 1; }
# SONA_BENCH_TOOL: tree to take the sfu_bench source from (to measure the baseline with the new tool). SONA_BENCH_SECURE=0: v4 server.
TOOL="${SONA_BENCH_TOOL:-$SRC}"
SECURE="${SONA_BENCH_SECURE:-1}"
g++ -O2 -std=c++20 -I "$TOOL/common" ${SONA_BENCH_CXXFLAGS:-} "$TOOL/tools/sfu_bench.cpp" "$TOOL/common/crypto/AeadOpenSsl.cpp" ${SONA_BENCH_LDFLAGS:-} -lssl -lcrypto -lpthread -o "$WORK/sfu_bench" || { echo "sfu_bench derlenemedi"; exit 1; }
BIN="$WORK/build-release/telsiz-server"
: > "$OUT"

run_case() {   # name, sfu_bench arguments...
    local name="$1"; shift
    local data="$WORK/data" conf="$WORK/server.conf"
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
    if [ "$SECURE" = 1 ] && [ ! -f "$WORK/tls.crt" ]; then "$BIN" -c "$conf" --gen-cert >/dev/null || exit 1; fi
    "$BIN" -c "$conf" >"$WORK/server-$name.log" 2>&1 &
    local pid=$!
    sleep 0.5
    local fd0 rss0
    fd0=$(ls /proc/$pid/fd | wc -l); rss0=$(awk '/VmRSS/{print $2}' /proc/$pid/status)
    local res
    res=$("$WORK/sfu_bench" --secure "$SECURE" --port $PORT --duration "$DUR" --server-pid $pid "$@")
    sleep 2   # session closes + maintenance round
    local fd1 rss1 limited
    fd1=$(ls /proc/$pid/fd | wc -l); rss1=$(awk '/VmRSS/{print $2}' /proc/$pid/status)
    limited=$(grep -o 'rate-limited [0-9]*' "$WORK/server-$name.log" | tail -1 | awk '{print $2}')
    kill $pid; wait $pid 2>/dev/null
    python3 - "$name" "$res" "${limited:-0}" "$fd0" "$fd1" "$rss0" "$rss1" >>"$OUT" <<'PY'
import json, sys
name, res, lim, fd0, fd1, r0, r1 = sys.argv[1:]
d = json.loads(res)
d.update({"case": name, "server_rate_limited": int(lim), "fd_before": int(fd0), "fd_after": int(fd1),
          "rss_kb_idle_before": int(r0), "rss_kb_idle_after": int(r1)})
print(json.dumps(d, ensure_ascii=False))
PY
}

# --- voice scaling: N clients, 3 speakers (realistic room)
for n in 2 5 10 25 50 100; do run_case "voice-n$n" --clients $n --speakers $((n < 3 ? n : 3)); done
# --- stream profiles: 5 clients, 2 speakers (one broadcasting), 4 viewers, stream sound on
#     pps = kbps*1000/8/1176 * (1 + FEC); default FEC K=10 (10%), K=4 (25%) on heavy loss
run_case "1080p30-6M"   --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 30 --video-pps 702
run_case "1080p60-10M"  --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 1169
run_case "1440p60-20M"  --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 2339
run_case "4k60-40M"     --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 4677
run_case "4k60-40M-fec25" --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 5315
run_case "1080p60-nack500" --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 1169 --nack-pps 500
run_case "4k60-25subs"  --clients 26 --speakers 3 --video-subs 25 --stream-audio 1 --video-fps 60 --video-pps 4677
# --- 25 speakers under a connection storm (secure mode only)
run_case "voice-25spk" --clients 25 --speakers 25
if [ "$SECURE" = 1 ]; then run_case "voice-25spk-storm200" --clients 25 --speakers 25 --storm-rate 200; fi
# --- abuse: flood above the rate limit (broadcaster = speaker 0)
run_case "flood-12k"    --clients 5 --speakers 2 --video-subs 4 --stream-audio 1 --video-fps 60 --video-pps 12000

python3 - "$OUT" <<'PY' || FAIL=1
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1])]
fail = []
print(f"\n{'scenario':<18}{'cpu%':>6}{'rssMB':>7}{'voiceloss%':>11}{'vc p99us':>10}{'speaker0%':>12}"
      f"{'videoloss%':>13}{'video p99us':>12}{'streamaud%':>11}{'limited':>11}{'osRcv':>7}{'fd±':>5}")
for r in rows:
    v, vi, sa = r["voice"], r["video"], r["stream_audio"]
    print(f"{r['case']:<18}{r['server']['cpu_pct']:>6.1f}{r['server']['hwm_kb']/1024:>7.1f}{v['loss_pct']:>11.2f}"
          f"{v['p99_us']:>10}{r['voice_speaker0_loss_pct']:>12.2f}{vi['loss_pct']:>13.2f}{vi['p99_us']:>12}"
          f"{sa['loss_pct']:>11.2f}{r['server_rate_limited']:>11}{r['os_udp']['rcvbuf_errors']:>7}"
          f"{r['fd_after']-r['fd_before']:>5}")
    normal = not r["case"].startswith("flood")
    if normal and r["server_rate_limited"] > 0: fail.append(f"{r['case']}: rate limiting at normal load ({r['server_rate_limited']})")
    if normal and v["loss_pct"] > 1.0 and r["os_udp"]["rcvbuf_errors"] == 0: fail.append(f"{r['case']}: voice loss %{v['loss_pct']:.2f}")
    if r["fd_after"] - r["fd_before"] > 2: fail.append(f"{r['case']}: fd increase after close {r['fd_after']-r['fd_before']}")
    if not normal and r["voice_speaker0_loss_pct"] > 1.0: fail.append(f"{r['case']}: the streamer's voice dropped under flood (%{r['voice_speaker0_loss_pct']:.1f})")
print("\nRESULT:", "FAILED\n" + "\n  ".join(fail) if fail else "ALL BENCHMARK THRESHOLDS MET")
sys.exit(1 if fail else 0)
PY
echo "Result file: $OUT"
exit $FAIL
