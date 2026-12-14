#!/usr/bin/env bash
# =============================================================================
#  Sona server capacity / overload test (Linux/WSL, isolated, local) — single command
#    bash scripts/stress-server-linux.sh [source_dir] [stress.py options...]
#    example: bash scripts/stress-server-linux.sh ~/sona-it17/src --only B1,C --duration 10
#
#  The Release server + tools/sfu_bench are built; tools/soak/stress.py runs profiles in steps (a profile stops at its
#  first failing step; the run stops at the memory/RSS safety limit). Only 127.0.0.1, separate port (17940),
#  temporary data directories. SYNTHETIC load: no real encoder/decoder. Result: $WORK/stress-<time>.{jsonl,md}
# =============================================================================
set -uo pipefail
SRC="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
[ $# -gt 0 ] && shift
WORK="${SONA_STRESS_WORK:-$HOME/.cache/sona-stress}"
mkdir -p "$WORK"
cmake -S "$SRC/server" -B "$WORK/build-release" -G Ninja -DCMAKE_BUILD_TYPE=Release >"$WORK/cmake.log" 2>&1 || { tail -20 "$WORK/cmake.log"; exit 1; }
cmake --build "$WORK/build-release" --parallel >/dev/null 2>&1 || { echo "server build failed"; exit 1; }
g++ -O2 -std=c++20 -I "$SRC/common" "$SRC/tools/sfu_bench.cpp" "$SRC/common/crypto/AeadOpenSsl.cpp" -lssl -lcrypto -lpthread \
    -o "$WORK/sfu_bench" || { echo "sfu_bench derlenemedi"; exit 1; }
exec python3 "$SRC/tools/soak/stress.py" --bin "$WORK/build-release/telsiz-server" --bench "$WORK/sfu_bench" --work "$WORK" "$@"
