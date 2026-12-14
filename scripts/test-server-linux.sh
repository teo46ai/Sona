#!/usr/bin/env bash
# =============================================================================
#  Sona sunucusu — Linux izole test paketi (tek komut)
#    ./scripts/test-server-linux.sh [kaynak_dizini]
#
#  What it does:
#    1) Release and ASan/UBSan(LSan) Debug server builds (separate directories)
#    2) For each build: temporary data directory + activity package + local port
#       - tests/server_smoke.py
#       - tests/server_limits.py
#    3) Non zero exit code on failure; every step is written into the result matrix (printed on early exit too)
#  SONA_TEST_SELFTEST=1: exercises the reporter with fake steps without building (exit 1 expected).
#  Does not touch Windows build/vcpkg directories; no network; does not connect to a production server.
# =============================================================================
set -uo pipefail

SRC="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
WORK="${SONA_TEST_WORK:-$HOME/.cache/sona-it3}"
PASS="testpass"
PORT_REL=17877
PORT_SAN=17878
FAIL=0

# if libssl-dev cannot be installed system wide (no root) a locally extracted copy is used (see docs/BUILD_AND_TEST.md)
SSL_DEPS="${SONA_OPENSSL_ROOT:-$HOME/.local/sona-deps/root/usr}"
SSL_CMAKE=()   # FindOpenSSL cannot find the multiarch subdirectory itself: paths given explicitly
if [ ! -f /usr/include/openssl/ssl.h ] && [ -f "$SSL_DEPS/include/openssl/ssl.h" ]; then
    export CPATH="$SSL_DEPS/include:$SSL_DEPS/include/x86_64-linux-gnu"
    export LIBRARY_PATH="$SSL_DEPS/lib/x86_64-linux-gnu"
    SSL_CMAKE=(-DOPENSSL_INCLUDE_DIR="$SSL_DEPS/include" -DOPENSSL_SSL_LIBRARY="$SSL_DEPS/lib/x86_64-linux-gnu/libssl.so" -DOPENSSL_CRYPTO_LIBRARY="$SSL_DEPS/lib/x86_64-linux-gnu/libcrypto.so")
fi

log()  { printf '\n==> %s\n' "$*"; }
# Result matrix: every step is recorded per backend as PASSED / FAILED / SKIPPED (a table is printed at the end)
RES=()
rec()  { RES+=("$1|$2|$3|${4:-}"); }                      # backend | test | durum | not
LASTERR=""
mark() { local before="$1" be="$2" name="$3"; if [ "$FAIL" -eq "$before" ]; then rec "$be" "$name" PASSED; else rec "$be" "$name" FAILED "$LASTERR"; fi; }
fail() { printf 'ERROR: %s\n' "$*" >&2; LASTERR="$*"; FAIL=$((FAIL+1)); }   # counter: so mark() can also tell later errors apart

cleanup() {
    [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null
    wait "${SRV_PID:-}" 2>/dev/null
    SRV_PID=""
}

# The matrix is printed on every exit path; a run left half way never counts as successful
DONE=0
summary() {
    local r be name st note npass=0 nfail=0 nskip=0
    printf '\n==== RESULT MATRIX (per backend) ====\n'
    printf '%-18s %-34s %-10s %s\n' BACKEND/BUILD TEST STATUS NOTE
    for r in "${RES[@]}"; do
        IFS='|' read -r be name st note <<<"$r"
        printf '%-18s %-34s %-10s %s\n' "$be" "$name" "$st" "$note"
        case "$st" in PASSED) npass=$((npass+1));; SKIPPED) nskip=$((nskip+1));; *) nfail=$((nfail+1));; esac
    done
    printf 'TOTAL: passed %d, failed %d, skipped %d\n' "$npass" "$nfail" "$nskip"
    if [ "$DONE" -ne 1 ]; then printf '\nRESULT: FAILED (run stopped early)\n'; return 1; fi
    if [ "$FAIL" -ne 0 ] || [ "$nfail" -ne 0 ]; then printf '\nRESULT: FAILED (details: %s/server-*.log)\n' "$WORK"; return 1; fi
    printf '\nRESULT: ALL LINUX TESTS PASSED\n'
}
on_exit() { local rc=$?; cleanup; summary || rc=1; exit "$rc"; }
trap on_exit EXIT

if [ "${SONA_TEST_SELFTEST:-0}" = 1 ]; then
    b=$FAIL; true | tail -1 || fail "self test successful step (exit $?)"; mark $b selftest gecmesi-gereken
    b=$FAIL; false | tail -1 || fail "self test pipeline (exit $?)"; mark $b selftest kalmasi-gereken
    b=$FAIL; true | tail -1 || fail "self test (exit $?)"; mark $b selftest hatadan-sonra-gecen
    b=$FAIL; sh -c 'exit 7' | tail -1 || fail "self test second error (exit $?)"; mark $b selftest ikinci-kalan
    rec selftest atlanmasi-gereken SKIPPED "self test"
    DONE=1
    exit 0
fi

build() {
    local dir="$1"; shift
    log "Derleme: $dir"
    cmake -S "$SRC/server" -B "$WORK/$dir" -G Ninja "${SSL_CMAKE[@]}" "$@" >"$WORK/$dir.cmake.log" 2>&1 \
        || { local rc=$?; tail -30 "$WORK/$dir.cmake.log"; fail "cmake ($dir, exit $rc)"; rec "$dir" build FAILED "$LASTERR"; return 1; }
    # No stale binary: if the build fails the server of the previous run must not be tested
    rm -f "$WORK/$dir/telsiz-server"
    cmake --build "$WORK/$dir" --parallel 2>&1 | tail -5 \
        || { fail "cmake --build ($dir, exit $?)"; rec "$dir" build FAILED "$LASTERR"; return 1; }
    [ -x "$WORK/$dir/telsiz-server" ] || { fail "no binary ($dir)"; rec "$dir" build FAILED "$LASTERR"; return 1; }
    rec "$dir" build PASSED
}

prepare_data() {
    local data="$1"
    rm -rf "$data"
    mkdir -p "$data/activities/deneme"
    cat > "$data/activities/deneme/activity.conf" <<'EOF'
name = Deneme Etkinligi
icon = emoji:x
entry = main.qml
max_players = 4
EOF
    printf 'import QtQuick\nRectangle { color: "red" }\n' > "$data/activities/deneme/main.qml"
}

run_suite() {
    local tag="$1" bin="$2" port="$3" storage="${4:-file}"
    local data="$WORK/data-$tag" conf="$WORK/server-$tag.conf"
    prepare_data "$data"
    cat > "$conf" <<EOF
server_name = SonaTest
port = $port
bind = 127.0.0.1
password = $PASS
max_users = 16
history_size = 100
allow_channel_edit = true
max_channels = 20
file_quota_mb = 256
max_file_mb = 32
data_dir = $data
activities_allow = *
channels = genel
$([ "$storage" = sqlite ] && echo "storage = sqlite")
EOF
    if [ "${tag%%-*}" = "asan" ]; then
        export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1:strict_string_checks=1"
        export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"
    fi
    if [ ! -f "$WORK/tls.crt" ]; then
        "$bin" -c "$conf" --gen-cert >/dev/null || { fail "$tag: could not create the certificate (exit $?)"; rec "$tag/$storage" gen-cert FAILED "$LASTERR"; return 1; }
    fi
    log "Server running: $tag (port $port)"
    "$bin" -c "$conf" >"$WORK/server-$tag.log" 2>&1 &
    SRV_PID=$!
    sleep 1
    if ! kill -0 "$SRV_PID" 2>/dev/null; then
        tail -30 "$WORK/server-$tag.log"; fail "$tag: server did not start"; rec "$tag/$storage" server-start FAILED "$LASTERR"; SRV_PID=""; return 1
    fi

    log "Smoke: $tag"
    SMOKE_DATA="$data" python3 "$SRC/tests/server_smoke.py" 127.0.0.1 "$port" "$PASS" | tail -6
    local rc_smoke=${PIPESTATUS[0]}
    [ "$rc_smoke" -eq 0 ] || fail "$tag: server_smoke failed (exit $rc_smoke)"
    rec "$tag/$storage" server_smoke $([ "$rc_smoke" -eq 0 ] && echo PASSED || echo FAILED) "exit $rc_smoke"

    log "Limits/integrity: $tag"
    python3 "$SRC/tests/server_limits.py" 127.0.0.1 "$port" "$PASS" "$data" | tail -12
    local rc_limits=${PIPESTATUS[0]}
    [ "$rc_limits" -eq 0 ] || fail "$tag: server_limits failed (exit $rc_limits)"
    rec "$tag/$storage" server_limits $([ "$rc_limits" -eq 0 ] && echo PASSED || echo FAILED) \
        "$([ "$storage" = sqlite ] && echo 'S-09 history-directory permission block is skipped (specific to file paths); counterpart: server_sqlite_fault.py')"

    log "Network lifecycle / protocol fuzz: $tag"
    # full output is kept (it. 17 R1: the text of an intermittent error was lost to tail before); screen gets last lines + HATA lines
    SONA_SANITIZER=$([ "${tag%%-*}" = asan ] && echo 1 || echo 0)         python3 "$SRC/tests/server_network.py" 127.0.0.1 "$port" "$PASS" "$SRV_PID" \
        > "$WORK/network-$tag-$storage.out" 2>&1
    local rc_net=$?
    { grep -E "FAIL|watchdog" "$WORK/network-$tag-$storage.out"; tail -8 "$WORK/network-$tag-$storage.out"; } | awk '!seen[$0]++'
    [ "$rc_net" -eq 0 ] || fail "$tag: server_network failed (exit $rc_net; full output $WORK/network-$tag-$storage.out, server log next to it)"
    rec "$tag/$storage" server_network $([ "$rc_net" -eq 0 ] && echo PASSED || echo FAILED) "exit $rc_net"

    local rc_int=0
    if [ "$storage" = file ]; then
        log "Disk error / integrity: $tag"
        python3 "$SRC/tests/server_integrity.py" 127.0.0.1 "$port" "$PASS" "$data" | tail -6
        rc_int=${PIPESTATUS[0]}
        [ "$rc_int" -eq 0 ] || fail "$tag: server_integrity failed (exit $rc_int)"
        rec "$tag/$storage" server_integrity $([ "$rc_int" -eq 0 ] && echo PASSED || echo FAILED) "exit $rc_int"
    else
        rec "$tag/$storage" server_integrity SKIPPED "puts /dev/full symlinks on file paths; sqlite counterpart: server_sqlite_fault.py + test_sqlite_store.cpp"
        # server_integrity puts /dev/full symlinks on flat file paths: for sqlite ENOSPC/permission/corruption
        # are exercised in tests/test_sqlite_store.cpp (RLIMIT_FSIZE, read only directory, corrupt db) and migration_test.py
        log "Disk error: $tag (sqlite: covered in unit tests, skipped here)"
    fi

    cleanup   # SIGTERM -> clean shutdown -> LSan reports leaks at exit
    local rc_san=0
    if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/server-$tag.log"; then
        grep -m3 -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/server-$tag.log"
        fail "$tag: sanitizer report (details: $WORK/server-$tag.log)"
        rc_san=1
    fi
    rec "$tag/$storage" sanitizer-report $([ "$rc_san" -eq 0 ] && echo PASSED || echo FAILED) "$([ "${tag%%-*}" = asan ] && echo '' || echo 'Release build: no sanitizer')"
    [ "$rc_smoke" -eq 0 ] && [ "$rc_limits" -eq 0 ] && [ "$rc_net" -eq 0 ] && [ "$rc_int" -eq 0 ] && [ "$rc_san" -eq 0 ]
}

mkdir -p "$WORK"
log "Kaynak: $SRC"
log "SQLite: $(sed -n 's/^SQLite[^0-9]*\([0-9.]*\).*/\1/p' "$SRC/third_party/sqlite/SQLITE_VERSION.txt" | head -1) — $(head -c 300 "$SRC/third_party/sqlite/SQLITE_VERSION.txt" | tr '\n' ' ')"
log "Work directory: $WORK"

build build-release -DCMAKE_BUILD_TYPE=Release || exit 1
build build-asan -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1" \
    -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" || exit 1

# Client network core (Qt-free parts): protocol fuzz (ASan/UBSan) + transport close race (TSan)
log "UDP media protection (ASan/UBSan)"
b=$FAIL
g++ -std=c++20 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$SRC/common" "$SRC/tests/test_media_crypto.cpp" "$SRC/common/crypto/AeadOpenSsl.cpp" -lcrypto -lpthread -o "$WORK/media_crypto" && "$WORK/media_crypto" | tail -2 || fail "test_media_crypto (exit $?)"
mark $b asan test_media_crypto
log "Protokol fuzz (ASan/UBSan)"
b=$FAIL
g++ -std=c++20 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$SRC/common" -I"$SRC/client/src"     "$SRC/tests/fuzz_protocol.cpp" "$SRC/client/src/audio/JitterBuffer.cpp" -o "$WORK/fuzz_protocol"     && ASAN_OPTIONS=detect_leaks=1 "$WORK/fuzz_protocol" 200000 | tail -2 || fail "fuzz_protocol (exit $?)"
mark $b asan fuzz_protocol
log "Limiter key IPv6 /64 (ASan/UBSan)"
b=$FAIL
g++ -std=c++20 -g -O1 -fsanitize=address,undefined -I"$SRC/server/src" "$SRC/tests/test_ipkey.cpp" -lpthread -o "$WORK/ipkey" && "$WORK/ipkey" | tail -2 || fail "test_ipkey (exit $?)"
mark $b asan test_ipkey
log "Presentation seccomp network filter (including arch/x32/io_uring)"
b=$FAIL
g++ -std=c++20 -g -O1 -I"$SRC/server/src" "$SRC/tests/test_seccomp_net.cpp" -lpthread -o "$WORK/seccomp_net" && "$WORK/seccomp_net" | tail -2 || fail "test_seccomp_net (exit $?)"
mark $b release test_seccomp_net
log "Activity package scan (ASan/UBSan, including ctime/inode edge case)"
b=$FAIL
g++ -std=c++20 -g -O1 -fsanitize=address,undefined -I"$SRC/common" -I"$SRC/server/src" "$SRC/tests/test_activity_scan.cpp"     -o "$WORK/activity_scan" && "$WORK/activity_scan" | tail -2 || fail "test_activity_scan (exit $?)"
mark $b asan test_activity_scan
log "MediaTransport protected mode and key renewal (TSan)"
b=$FAIL
g++ -std=c++20 -g -O1 -fsanitize=thread -I"$SRC/common" -I"$SRC/client/src" "$SRC/tests/test_media_transport.cpp" "$SRC/client/src/net/MediaTransport.cpp" "$SRC/client/src/platform/Platform.cpp" "$SRC/common/crypto/AeadOpenSsl.cpp" -lcrypto -lpthread -o "$WORK/media_tsan" && TSAN_OPTIONS="halt_on_error=1:exitcode=66" "$WORK/media_tsan" > "$WORK/media_tsan.log" 2>&1 && tail -1 "$WORK/media_tsan.log" || { rc=$?; tail -30 "$WORK/media_tsan.log"; fail "media_transport TSan (exit $rc)"; }
mark $b tsan media_transport
log "MediaTransport shutdown race (TSan)"
b=$FAIL
g++ -std=c++20 -g -O1 -fsanitize=thread -I"$SRC/common" -I"$SRC/client/src" "$SRC/tests/test_transport_close.cpp"     "$SRC/client/src/net/MediaTransport.cpp" "$SRC/client/src/platform/Platform.cpp" "$SRC/common/crypto/AeadOpenSsl.cpp" -lcrypto -lpthread -o "$WORK/transport_tsan"     && TSAN_OPTIONS="halt_on_error=1:exitcode=66" "$WORK/transport_tsan" 100 > "$WORK/transport_tsan.log" 2>&1     && tail -2 "$WORK/transport_tsan.log" || { rc=$?; tail -20 "$WORK/transport_tsan.log"; fail "transport TSan (exit $rc)"; }
mark $b tsan transport_close

run_suite release "$WORK/build-release/telsiz-server" "$PORT_REL"
run_suite asan "$WORK/build-asan/telsiz-server" "$PORT_SAN"
# SQLite backend (experimental): same suite, fresh data directory + "storage = sqlite"
run_suite release-sql "$WORK/build-release/telsiz-server" "$PORT_REL" sqlite
run_suite asan-sql "$WORK/build-asan/telsiz-server" "$PORT_SAN" sqlite

log "TLS identity and connection acceptance"
for tag in release asan; do
    b=$FAIL
    ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" python3 "$SRC/tests/server_tls.py" "$WORK/build-$tag/telsiz-server" 17886 "$WORK/tls-$tag" | tail -4 || fail "server_tls ($tag) (exit $?)"
    if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/tls-$tag/server.log"; then fail "server_tls sanitizer raporu ($tag)"; fi
    mark $b "tls/$tag" server_tls
    b=$FAIL
    ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" python3 "$SRC/tests/server_udp_crypto.py" "$WORK/build-$tag/telsiz-server" 17887 "$WORK/udp-$tag" | tail -4 || fail "server_udp_crypto ($tag) (exit $?)"
    if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/udp-$tag/server.log"; then fail "server_udp_crypto sanitizer raporu ($tag)"; fi
    mark $b "udp/$tag" server_udp_crypto
    b=$FAIL
    ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" python3 "$SRC/tests/server_capture.py" "$WORK/build-$tag/telsiz-server" 17888 "$WORK/cap-$tag" | tail -4 || fail "server_capture ($tag) (exit $?)"
    mark $b "capture/$tag" server_capture
    b=$FAIL
    python3 "$SRC/tests/server_auth_name.py" "$WORK/build-$tag/telsiz-server" 17887 "$WORK/authname-$tag" | tail -8 || fail "server_auth_name ($tag) (exit $?)"
    mark $b "authname/$tag" server_auth_name
    b=$FAIL
    ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" python3 "$SRC/tests/server_tls_reload.py" "$WORK/build-$tag/telsiz-server" 17885 "$WORK/tlsreload-$tag" | tail -16 || fail "server_tls_reload ($tag) (exit $?)"
    if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/tlsreload-$tag/server.log"; then fail "server_tls_reload sanitizer raporu ($tag)"; fi
    mark $b "tlsreload/$tag" server_tls_reload
done

log "Certificate admin tool (fake certbot; no real Let's Encrypt call)"
b=$FAIL
bash "$SRC/tests/cert_admin_test.sh" "$SRC" "$WORK/certadm" | tail -3 || fail "cert_admin_test (exit $?)"
mark $b "certadmin" cert_admin_test

log "Activity / Plugin SDK server behaviour"
for tag in release asan; do
    for be in file sqlite; do
        b=$FAIL
        ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" python3 "$SRC/tests/server_activity.py" \
            "$WORK/build-$tag/telsiz-server" 17885 "$WORK/act-$tag-$be" --storage $be | tail -1 || fail "server_activity ($tag/$be) (exit $?)"
        if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/act-$tag-$be/server.log"; then
            fail "server_activity sanitizer raporu ($tag/$be)"
        fi
        mark $b "$be/$tag" server_activity
    done
done

log "Admin panel (F), DM clearing (E), atomic room creation (H)"
for tag in release asan; do
    for be in file sqlite; do
        b=$FAIL
        ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" python3 "$SRC/tests/server_admin.py" \
            "$WORK/build-$tag/telsiz-server" 17886 "$WORK/adm-$tag-$be" --storage $be | tail -4 || fail "server_admin ($tag/$be) (exit $?)"
        if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/adm-$tag-$be/server.log"; then
            fail "server_admin sanitizer raporu ($tag/$be)"
        fi
        mark $b "$be/$tag" server_admin
    done
done

log "Plugin management (15.2.2 F): upload, ZIP validation (malicious archives), install/enable/disable/update/remove"
for tag in release asan; do
    for be in file sqlite; do
        b=$FAIL
        ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" timeout 600 python3 "$SRC/tests/server_plugins.py" \
            "$WORK/build-$tag/telsiz-server" 17887 "$WORK/plug-$tag-$be" --storage $be | tail -1 || fail "server_plugins ($tag/$be) (exit $?)"
        if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/plug-$tag-$be/server.log"; then
            fail "server_plugins sanitizer raporu ($tag/$be)"
        fi
        mark $b "$be/$tag" server_plugins
    done
done

log "SQLite birim testi (ASan/UBSan)"
b=$FAIL
gcc -O2 -DSQLITE_THREADSAFE=2 -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_DQS=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_WAL_SYNCHRONOUS=1 \
    -c "$SRC/third_party/sqlite/sqlite3.c" -o "$WORK/sqlite3.o" && \
g++ -std=c++20 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DSONA_WITH_SQLITE -I"$SRC/common" -I"$SRC/server/src" \
    -I"$SRC/third_party/sqlite" "$SRC/tests/test_sqlite_store.cpp" "$WORK/sqlite3.o" -o "$WORK/t_sqlite" && \
mkdir -p "$WORK/t_sqlite_dir" && ASAN_OPTIONS=detect_leaks=1 "$WORK/t_sqlite" "$WORK/t_sqlite_dir" | tail -2 || fail "test_sqlite_store (exit $?)"
mark $b sqlite test_sqlite_store

log "Storage characterisation: file and sqlite dumps must be identical"
b=$FAIL
rm -rf "$WORK/chr-f" "$WORK/chr-s"; mkdir -p "$WORK/chr-f" "$WORK/chr-s"
SONA_STORAGE=file python3 "$SRC/tests/server_storage.py" "$WORK/build-release/telsiz-server" 17881 "$WORK/chr-f" --dump "$WORK/chr-f.json" | tail -1 || fail "server_storage (file) (exit $?)"
mark $b file server_storage
b=$FAIL
SONA_STORAGE=sqlite python3 "$SRC/tests/server_storage.py" "$WORK/build-release/telsiz-server" 17882 "$WORK/chr-s" --dump "$WORK/chr-s.json" | tail -1 || fail "server_storage (sqlite) (exit $?)"
cmp "$WORK/chr-f.json" "$WORK/chr-s.json" || fail "file/sqlite characterisation dumps differ"
mark $b sqlite "server_storage + dump equality"

log "Migration / export / backup / restore / lifecycle"
for tag in release asan; do
    b=$FAIL
    rm -rf "$WORK/mig-$tag"; mkdir -p "$WORK/mig-$tag"
    ASAN_OPTIONS="detect_leaks=1" python3 "$SRC/tests/migration_test.py" "$WORK/build-$tag/telsiz-server" "$WORK/mig-$tag" | tail -1 || fail "migration_test ($tag) (exit $?)"
    mark $b "sqlite/$tag" migration_test
done

log "SQLite server level disk full (RLIMIT_FSIZE injection)"
for tag in release asan; do
    b=$FAIL
    rm -rf "$WORK/flt-$tag"; mkdir -p "$WORK/flt-$tag"
    ASAN_OPTIONS="detect_leaks=1" python3 "$SRC/tests/server_sqlite_fault.py" "$WORK/build-$tag/telsiz-server" 17883 "$WORK/flt-$tag" | tail -1 || fail "server_sqlite_fault ($tag) (exit $?)"
    mark $b "sqlite/$tag" server_sqlite_fault
done

log "SQLite WAL growth (long reader / backup) — measurement"
b=$FAIL
rm -rf "$WORK/walg"; mkdir -p "$WORK/walg"
python3 "$SRC/tests/sqlite_wal_growth.py" "$WORK/build-release/telsiz-server" 17884 "$WORK/walg" 100000 | tail -12 || fail "sqlite_wal_growth (exit $?)"
mark $b "sqlite/release" sqlite_wal_growth

# Data integrity after an unexpected kill (SIGKILL): the test starts/kills the server itself
for tag in release asan release:sqlite asan:sqlite; do
    be="${tag#*:}"; [ "$be" = "$tag" ] && be=file; tag="${tag%%:*}"
    log "SIGKILL kurtarma: $tag ($be)"
    b=$FAIL
    rm -f "$WORK/crash-server.log"
    SONA_STORAGE=$be ASAN_OPTIONS="detect_leaks=1" python3 "$SRC/tests/server_crash.py" "$WORK/build-$tag/telsiz-server" 17879 "$WORK" | tail -3
    rc=${PIPESTATUS[0]}
    [ "$rc" -eq 0 ] || fail "$tag/$be: server_crash failed (exit $rc)"
    if grep -q -E "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$WORK/crash-server.log"; then
        fail "$tag/$be: server_crash sanitizer raporu"
    fi
    mark $b "$be/$tag" server_crash
done

DONE=1
