#!/usr/bin/env bash
# Presentation conversion end to end: real server + LibreOffice + poppler + PPTX fixtures.
# Use: scripts/test-presentation-linux.sh <server binary> <fixture dir> [sandbox: auto|require|off]
# 16.3: CONVERT_MEM_MB=<MiB> memory budget; SONA_PRES_ONLY / SONA_PRES_EXPECT / SONA_PRES_CONCURRENT (tests/server_presentation.py)
set -u
BIN="$1"; FIX="$2"; MODE="${3:-require}"
SRC="$(cd "$(dirname "$0")/.." && pwd)"
W="${SONA_PRES_WORK:-$HOME/.cache/sona-pres}"
PORT=17991; PASS=testpass
rm -rf "$W/data"; mkdir -p "$W/data/activities/deneme"; cd "$W"
printf 'name = Deneme\nicon = emoji:x\nentry = main.qml\nmax_players = 4\n' > "$W/data/activities/deneme/activity.conf"
printf 'import QtQuick\nRectangle { color: "red" }\n' > "$W/data/activities/deneme/main.qml"
cat > "$W/server.conf" <<EOF
server_name = SunumTest
port = $PORT
bind = 127.0.0.1
password = $PASS
data_dir = $W/data
channels = genel
max_file_mb = 64
convert_sandbox = $MODE
activities_allow = *
${CONVERT_MEM_MB:+convert_mem_mb = $CONVERT_MEM_MB}
EOF
[ -f "$W/tls.crt" ] || "$BIN" -c "$W/server.conf" --gen-cert >/dev/null
"$BIN" -c "$W/server.conf" > "$W/server.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null' EXIT
sleep 1
"${PY:-python3}" "$SRC/tests/server_presentation.py" 127.0.0.1 $PORT $PASS "$FIX"
rc=$?
if pgrep -u "$(id -u)" -f "soffice.bin.*$W/data" >/dev/null; then echo "  FAIL an orphan soffice.bin process is left"; rc=1; fi
echo "--- server log (presentation lines) ---"
grep -E "presentation|WARNING" "$W/server.log" | cut -c1-400 | tail -60
exit $rc
