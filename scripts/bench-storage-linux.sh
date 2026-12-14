#!/usr/bin/env bash
# =============================================================================
#  Sona storage benchmark (Linux/WSL2) — synthetic data, NO real data
#    ./scripts/bench-storage-linux.sh [source_dir]
#  Env:  SONA_STORAGE_SETS="kucuk orta buyuk"   (default: kucuk orta)
#          SONA_STORAGE_BACKENDS="file sqlite"    (default: file)
#          SONA_STORAGE_WORK=~/.cache/sona-storage  SONA_STORAGE_REPS=20
#  Data is generated (tools/storage_gen.py, fixed seed), a WORKING COPY is taken for every run;
#  nothing is written into the generated data directory or the source tree. The cache is WARM (no root: cannot drop_caches).
# =============================================================================
set -uo pipefail
SRC="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
WORK="${SONA_STORAGE_WORK:-$HOME/.cache/sona-storage}"
SETS="${SONA_STORAGE_SETS:-kucuk orta}"
BACKENDS="${SONA_STORAGE_BACKENDS:-file}"
REPS="${SONA_STORAGE_REPS:-20}"
mkdir -p "$WORK"

DEFS=""
[[ "$BACKENDS" == *sqlite* ]] && DEFS="-DSONA_BENCH_SQLITE -I$SRC/third_party/sqlite -I$SRC/server/src"
echo "==> Derleme"
if [[ "$BACKENDS" == *sqlite* ]]; then
    if [ ! -f "$WORK/sqlite3.o" ] || [ "$SRC/third_party/sqlite/sqlite3.c" -nt "$WORK/sqlite3.o" ]; then
        gcc -O2 -c -DSQLITE_THREADSAFE=2 -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_DQS=0 -DSQLITE_OMIT_LOAD_EXTENSION \
            -DSQLITE_DEFAULT_WAL_SYNCHRONOUS=1 "$SRC/third_party/sqlite/sqlite3.c" -o "$WORK/sqlite3.o" || exit 1
    fi
    g++ -std=c++20 -O2 -I"$SRC/common" -I"$SRC/server/src" $DEFS "$SRC/tools/storage_bench.cpp" "$WORK/sqlite3.o" \
        -lpthread -ldl -o "$WORK/storage_bench" || exit 1
else
    g++ -std=c++20 -O2 -I"$SRC/common" -I"$SRC/server/src" "$SRC/tools/storage_bench.cpp" -o "$WORK/storage_bench" || exit 1
fi

for set in $SETS; do
    data="$WORK/data-$set"
    if [ ! -f "$data/manifest.json" ]; then
        echo "==> Generating data: $set"
        rm -rf "$data"
        python3 "$SRC/tools/storage_gen.py" "$data" "$set" >/dev/null || exit 1
    fi
    read -r HOT DMA DMB HEAVY MAXID < <(python3 -I - "$data/manifest.json" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
print(m["hot_room"], m["hot_dm"][0], m["hot_dm"][1], m["heavy_user"], m["messages"])
PY
)
    for be in $BACKENDS; do
        run="$WORK/run-$set-$be"
        rm -rf "$run"; cp -a "$data" "$run"
        echo "==> $set / $be  (veri: $(du -sb "$data" | cut -f1) bayt)"
        if [ "$be" = sqlite ]; then   # first import from the file data in a separate process (time + peak RSS), then measure
            rm -f "$run"/sona.db*
            "$WORK/storage_bench" sqlite-import "$run" "$HOT" "$DMA" "$DMB" "$HEAVY" "$MAXID" | tee "$WORK/results-$set-$be.jsonl"
            "$WORK/storage_bench" "$be" "$run" "$HOT" "$DMA" "$DMB" "$HEAVY" "$MAXID" "$REPS" | tee -a "$WORK/results-$set-$be.jsonl"
            # database files only (the source flat files stay beside for the import and are not counted)
            echo "{\"backend\":\"$be\",\"op\":\"disk_after_bytes\",\"value\":$(cat "$run"/sona.db "$run"/sona.db-wal 2>/dev/null | wc -c)}" | tee -a "$WORK/results-$set-$be.jsonl"
            continue
        fi
        "$WORK/storage_bench" "$be" "$run" "$HOT" "$DMA" "$DMB" "$HEAVY" "$MAXID" "$REPS" | tee "$WORK/results-$set-$be.jsonl"
        echo "{\"backend\":\"$be\",\"op\":\"disk_after_bytes\",\"value\":$(du -sb "$run" | cut -f1)}" | tee -a "$WORK/results-$set-$be.jsonl"
    done
done
