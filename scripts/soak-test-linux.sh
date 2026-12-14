#!/usr/bin/env bash
# =============================================================================
#  Sona long running endurance (soak) test (Linux/WSL, isolated, local) — single command
#    bash scripts/soak-test-linux.sh --mode smoke|quick|extended|soak|long [soak.py run options...]
#    bash scripts/soak-test-linux.sh stop latest | report latest | list
#
#  First the server (Release) and tools/sfu_bench are built (for "run" only; fast if the source is unchanged), then
#  tools/soak/soak.py runs. Only 127.0.0.1, separate port (17950), temporary data in the run directory; does not
#  connect to a production server. Runs: ${SONA_SOAK_RUNS:-~/.cache/sona-soak/runs}/<id>/ (state.json, telemetry.jsonl,
#  report.md/html, failure/). SYNTHETIC load: no real encoder/decoder.
#  Env: SONA_SOAK_SRC (source; default the root of this repository), SONA_SOAK_WORK (binaries; ~/.cache/sona-soak).
# =============================================================================
set -uo pipefail
SRC="${SONA_SOAK_SRC:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
WORK="${SONA_SOAK_WORK:-$HOME/.cache/sona-soak}"
RUNS="${SONA_SOAK_RUNS:-$WORK/runs}"
mkdir -p "$WORK" "$RUNS"
SOAK=(python3 "$SRC/tools/soak/soak.py" --runs "$RUNS")
case "${1:-}" in
    stop|report|list) exec "${SOAK[@]}" "$@" ;;
esac
[ "${1:-}" = run ] && shift
echo "building: server + sfu_bench ($WORK)"
cmake -S "$SRC/server" -B "$WORK/build-release" -G Ninja -DCMAKE_BUILD_TYPE=Release >"$WORK/cmake.log" 2>&1 || { tail -20 "$WORK/cmake.log"; exit 1; }
cmake --build "$WORK/build-release" --parallel >"$WORK/build.log" 2>&1 || { tail -20 "$WORK/build.log"; echo "server build failed"; exit 1; }
if [ ! -x "$WORK/sfu_bench" ] || [ "$SRC/tools/sfu_bench.cpp" -nt "$WORK/sfu_bench" ]; then
    g++ -O2 -std=c++20 -I "$SRC/common" "$SRC/tools/sfu_bench.cpp" "$SRC/common/crypto/AeadOpenSsl.cpp" -lssl -lcrypto -lpthread \
        -o "$WORK/sfu_bench" || { echo "sfu_bench derlenemedi"; exit 1; }
fi
exec "${SOAK[@]}" run --bin "$WORK/build-release/telsiz-server" --bench "$WORK/sfu_bench" "$@"
