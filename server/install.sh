#!/usr/bin/env bash
# =============================================================================
#  Sona Server setup and update (Ubuntu 22.04 / 24.04)
#  Usage:  sudo bash server/install.sh [--non-interactive]
#
#  First run: asks for the server settings and the first administrator (owner).
#  Later runs: rebuild and update only; settings, certificate, accounts and data are kept.
#
#  Non-interactive first run (secrets come from files, never from arguments):
#    SONA_SERVER_NAME, SONA_PUBLIC_ADDRESS, SONA_PORT, SONA_ADMIN_USER
#    SONA_SERVER_PASSWORD_FILE   server access password (random if unset)
#    SONA_ADMIN_PASSWORD_FILE    administrator password (required)
#    SONA_TLS_MODE               self-signed (default) | domain | ip
#    SONA_ACME_EMAIL
#  Other: SONA_BUILD_JOBS=N, SONA_ENABLE_PRESENTATION=1
#  Testing only: SONA_ROOT=<prefix>, SONA_SKIP_SYSTEM=1, SONA_PREBUILT=<server binary>
# =============================================================================
set -euo pipefail

ROOT="${SONA_ROOT:-}"
SKIP="${SONA_SKIP_SYSTEM:-0}"
INTERACTIVE=1
case "${1:-}" in
    "") ;;
    --non-interactive) INTERACTIVE=0 ;;
    *) echo "Usage: sudo bash server/install.sh [--non-interactive]"; exit 2 ;;
esac
[ -t 0 ] || [ "${SONA_ASSUME_TTY:-0}" = 1 ] || INTERACTIVE=0

die() { echo "ERROR: $*" >&2; exit 1; }
[ "$SKIP" = 1 ] || [ "${EUID}" -eq 0 ] || die "run as root:  sudo bash server/install.sh"

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[ -f "$SRC/server/CMakeLists.txt" ] && [ -f "$SRC/common/Protocol.h" ] || die "'server' and 'common' folders not found ($SRC)"
# shellcheck source=build-jobs.sh
. "$SRC/server/build-jobs.sh"

ETC="$ROOT/etc/telsiz"
CONF="$ETC/server.conf"
DATA="$ROOT/var/lib/telsiz"
BINDIR="$ROOT/usr/local/bin"
BIN="$BINDIR/telsiz-server"
MARKER="$ETC/.setup-incomplete"
PRESENTATION="${SONA_ENABLE_PRESENTATION:-0}"
BUILD=""
TMPFILES=()
HEARTBEAT=""
cleanup() {
    [ -z "$HEARTBEAT" ] || kill "$HEARTBEAT" 2>/dev/null || true
    [ -z "$BUILD" ] || rm -rf "$BUILD"
    for f in "${TMPFILES[@]:-}"; do [ -z "$f" ] || rm -f "$f"; done
}
trap cleanup EXIT

mkdir -p "$ROOT/run" 2>/dev/null || true
if command -v flock >/dev/null 2>&1; then
    exec 9>"${ROOT:-}/run/sona-install.lock"
    flock -n 9 || die "another setup is already running"
fi

run_as() { if [ "$SKIP" = 1 ]; then "$BIN" -c "$CONF" "$@"; else runuser -u telsiz -- "$BIN" -c "$CONF" "$@"; fi; }
own() { [ "$SKIP" = 1 ] || chown "$@"; }

# ---------------------------------------------------------------- questions
valid_admin_name() { [[ "$1" =~ ^[A-Za-z0-9._-]{1,32}$ ]]; }
# 10..128 characters, no control characters
admin_password_problem() {
    local LC_ALL=C p="$1"
    [ "${#p}" -ge 10 ] || { echo "it needs at least 10 characters"; return 0; }
    [ "${#p}" -le 128 ] || { echo "it is too long"; return 0; }
    case "$p" in *[[:cntrl:]]*) echo "it contains control characters"; return 0 ;; esac
    return 1
}
# The configuration file treats '#' as a comment and trims spaces
config_value_problem() {
    case "$1" in
        *[[:cntrl:]]*) echo "it contains control characters"; return 0 ;;
        *'#'*) echo "it cannot contain #"; return 0 ;;
        " "*|*" ") echo "it cannot start or end with a space"; return 0 ;;
    esac
    return 1
}
valid_address() { [[ "$1" =~ ^[A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?$ ]] || [[ "$1" =~ ^[0-9A-Fa-f:]{2,45}$ ]]; }
private_address() {
    case "$1" in
        10.*|127.*|192.168.*|169.254.*|172.1[6-9].*|172.2[0-9].*|172.3[01].*) return 0 ;;
        100.6[4-9].*|100.[7-9][0-9].*|100.1[01][0-9].*|100.12[0-7].*) return 0 ;;
        fe80:*|fc*:*|fd*:*|::1) return 0 ;;
    esac
    return 1
}
random_password() { openssl rand -base64 24 | tr -dc 'A-Za-z0-9' | head -c 16; }
secret_from_file() {   # first line of a file
    local line=""
    [ -r "$1" ] || die "cannot read secret file: $1"
    IFS= read -r line < "$1" || true
    printf '%s' "$line"
}

ask() {   # ask <variable> <question> [default]
    local __v="$1" __a=""
    if [ -n "${3:-}" ]; then printf '  %s [%s]: ' "$2" "$3"; else printf '  %s: ' "$2"; fi
    IFS= read -r __a || die "input closed"
    [ -n "$__a" ] || __a="${3:-}"
    printf -v "$__v" '%s' "$__a"
}
ask_secret() {   # ask_secret <variable> <question>
    local __a=""
    printf '  %s: ' "$2"
    IFS= read -r -s __a || die "input closed"
    echo
    printf -v "$1" '%s' "$__a"
}

ADMIN_USER="" ADMIN_PW=""
ask_admin() {
    local again problem
    if [ "$INTERACTIVE" = 0 ]; then
        ADMIN_USER="${SONA_ADMIN_USER:-admin}"
        [ -n "${SONA_ADMIN_PASSWORD_FILE:-}" ] || die "SONA_ADMIN_PASSWORD_FILE is required to create the owner account"
        ADMIN_PW="$(secret_from_file "$SONA_ADMIN_PASSWORD_FILE")"
        valid_admin_name "$ADMIN_USER" || die "invalid administrator name (letters, digits, . _ -; at most 32)"
        if problem="$(admin_password_problem "$ADMIN_PW")"; then die "administrator password: $problem"; fi
        return
    fi
    echo
    echo "Administrator account (owner). It manages the server from inside Sona."
    echo "Its password is separate from the server access password."
    while :; do
        ask ADMIN_USER "Administrator username" admin
        valid_admin_name "$ADMIN_USER" && break
        echo "  Use letters, digits, . _ - (at most 32)."
    done
    while :; do
        ask_secret ADMIN_PW "Administrator password (at least 10 characters)"
        if problem="$(admin_password_problem "$ADMIN_PW")"; then echo "  Not accepted: $problem."; continue; fi
        [ "$ADMIN_PW" != "${SERVER_PW:-}" ] || { echo "  Use a password different from the server access password."; continue; }
        ask_secret again "Confirm administrator password"
        [ "$again" = "$ADMIN_PW" ] && break
        echo "  The passwords do not match."
    done
}

SERVER_NAME="" PUBLIC_ADDRESS="" PORT="" SERVER_PW="" GENERATED_PW=0 TLS_MODE="self-signed" ACME_EMAIL=""
ask_server() {
    local again problem suggestion="" ips=()
    if [ "$SKIP" != 1 ] || [ -n "${SONA_HOST_IPS:-}" ]; then read -r -a ips <<< "${SONA_HOST_IPS:-$(hostname -I 2>/dev/null || true)}"; fi
    for again in "${ips[@]:-}"; do
        [ -n "$again" ] || continue
        [ -n "$suggestion" ] || suggestion="$again"
        private_address "$again" || { suggestion="$again"; break; }
    done
    if [ "$INTERACTIVE" = 0 ]; then
        SERVER_NAME="${SONA_SERVER_NAME:-Sona}"
        PUBLIC_ADDRESS="${SONA_PUBLIC_ADDRESS:-$suggestion}"
        PORT="${SONA_PORT:-7777}"
        if [ -n "${SONA_SERVER_PASSWORD_FILE:-}" ]; then SERVER_PW="$(secret_from_file "$SONA_SERVER_PASSWORD_FILE")"; fi
        TLS_MODE="${SONA_TLS_MODE:-self-signed}"
        ACME_EMAIL="${SONA_ACME_EMAIL:-}"
    else
        echo
        echo "Server settings"
        ask SERVER_NAME "Server display name" Sona
        if [ -n "$suggestion" ] && private_address "$suggestion"; then
            echo "  This machine only has private addresses (NAT or CGNAT is likely)."
            echo "  Enter the address your users will really connect to."
        elif [ "${#ips[@]}" -gt 1 ]; then
            echo "  Addresses on this machine: ${ips[*]}"
        fi
        while :; do
            ask PUBLIC_ADDRESS "Public IP address or host name" "$suggestion"
            valid_address "$PUBLIC_ADDRESS" && break
            echo "  Enter an IPv4/IPv6 address or a host name, without port."
        done
        while :; do
            ask PORT "Server port" 7777
            [[ "$PORT" =~ ^[0-9]{1,5}$ ]] && [ "$PORT" -ge 1 ] && [ "$PORT" -le 65535 ] && break
            echo "  Enter a number from 1 to 65535."
        done
        while :; do
            ask_secret SERVER_PW "Server access password (empty = generate one)"
            [ -n "$SERVER_PW" ] || break
            if problem="$(config_value_problem "$SERVER_PW")"; then echo "  Not accepted: $problem."; continue; fi
            ask_secret again "Confirm server access password"
            [ "$again" = "$SERVER_PW" ] && break
            echo "  The passwords do not match."
        done
        if ! private_address "$PUBLIC_ADDRESS"; then
            echo
            echo "TLS certificate"
            echo "  1) self-signed: users open the connection file (recommended, always works)"
            echo "  2) Let's Encrypt: needs 80/TCP reachable from the internet and certbot"
            ask again "Choose" 1
            if [ "$again" = 2 ]; then
                if [[ "$PUBLIC_ADDRESS" =~ [A-Za-z] ]] && [[ "$PUBLIC_ADDRESS" != *:* ]]; then TLS_MODE=domain; else TLS_MODE=ip; fi
                ask ACME_EMAIL "E-mail for Let's Encrypt (optional)"
            fi
        fi
    fi
    if [ -z "$SERVER_PW" ]; then SERVER_PW="$(random_password)"; GENERATED_PW=1; fi
    if problem="$(config_value_problem "$SERVER_PW")"; then die "server access password: $problem"; fi
    if problem="$(config_value_problem "$SERVER_NAME")"; then die "server name: $problem"; fi
    [ -z "$PUBLIC_ADDRESS" ] || valid_address "$PUBLIC_ADDRESS" || die "invalid public address: $PUBLIC_ADDRESS"
    [[ "$PORT" =~ ^[0-9]{1,5}$ ]] && [ "$PORT" -ge 1 ] && [ "$PORT" -le 65535 ] || die "invalid port: $PORT"
    case "$TLS_MODE" in self-signed|domain|ip) ;; *) die "SONA_TLS_MODE must be self-signed, domain or ip" ;; esac
}

# Writes the configuration from the example without passing secrets to other programs
write_config() {
    local line tmp="$CONF.new"
    : > "$tmp"
    chmod 600 "$tmp"
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            "server_name = "*) printf 'server_name = %s\n' "$SERVER_NAME" ;;
            "port = "*)        printf 'port = %s\n' "$PORT" ;;
            "password = "*)    printf 'password = %s\n' "$SERVER_PW" ;;
            "data_dir = "*)    printf 'data_dir = %s\n' "$DATA" ;;
            *)                 printf '%s\n' "$line" ;;
        esac
    done < "$SRC/server/server.conf.example" >> "$tmp"
    mv -f "$tmp" "$CONF"
}

FRESH=0
if [ ! -f "$CONF" ] || [ -f "$MARKER" ]; then FRESH=1; fi

echo "Sona Server setup"
if [ "$FRESH" = 1 ]; then
    echo "New installation."
    if [ ! -f "$CONF" ]; then ask_server; fi
    ask_admin
else
    echo "Existing installation: configuration, certificate, accounts and data are kept."
fi

# ---------------------------------------------------------------- packages
echo
echo "==> [1/6] Required packages"
if [ "$SKIP" != 1 ]; then
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq build-essential cmake libasio-dev libssl-dev openssl unzip >/dev/null
    if [ "$PRESENTATION" = 1 ]; then
        echo "    presentation converter (LibreOffice + poppler), this takes a few minutes"
        apt-get install -y -qq --no-install-recommends libreoffice-impress-nogui poppler-utils \
            fonts-crosextra-carlito fonts-crosextra-caladea fonts-liberation fonts-dejavu-core >/dev/null 2>&1 \
         || echo "    WARNING: LibreOffice could not be installed; presentations cannot be converted"
    fi
fi

# ---------------------------------------------------------------- build (the running server is not touched yet)
echo "==> [2/6] Compiling the server"
if [ -n "${SONA_PREBUILT:-}" ]; then
    NEWBIN="$SONA_PREBUILT"
else
    select_build_jobs
    echo "    Available memory: ${BUILD_MEM_MB} MiB, CPUs: ${BUILD_CPUS}"
    echo "    Build jobs: ${BUILD_JOBS}   (override with SONA_BUILD_JOBS)"
    CXXFLAGS_EXTRA=""
    if [ "$BUILD_LOW_MEMORY" = 1 ]; then
        echo "    Low-memory build mode enabled (slower compile, same program)."
        CXXFLAGS_EXTRA="$SONA_LOW_MEMORY_CXXFLAGS"
        swap_kb="$(awk '/^SwapFree:/ {print $2; exit}' "${SONA_MEMINFO:-/proc/meminfo}")"
        if [ $(( BUILD_MEM_MB + ${swap_kb:-0} / 1024 )) -lt 750 ]; then
            echo "    WARNING: memory is very low. If the build is killed, add swap first, for example:"
            echo "      sudo fallocate -l 1G /swapfile && sudo chmod 600 /swapfile && sudo mkswap /swapfile && sudo swapon /swapfile"
        fi
    fi
    BUILD="$(mktemp -d /tmp/sona-build.XXXXXX)"
    PFLAG=OFF
    [ "$PRESENTATION" != 1 ] || PFLAG=ON
    cmake -S "$SRC/server" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DSONA_ENABLE_PRESENTATION=$PFLAG \
          -DCMAKE_CXX_FLAGS="$CXXFLAGS_EXTRA" >"$BUILD/configure.log" 2>&1 \
        || { tail -n 20 "$BUILD/configure.log"; die "CMake configuration failed"; }
    echo "    Compiling server components. Server.cpp can take several minutes on a small machine."
    start=$SECONDS
    ( while sleep 30; do echo "    ... still compiling ($(( SECONDS - start )) s): $(grep -o 'Building C[X]* object [^ ]*' "$BUILD/build.log" 2>/dev/null | tail -1 | sed 's#.*/##; s#\.o$##')"; done ) 9>&- &
    HEARTBEAT=$!
    rc=0
    cmake --build "$BUILD" -j"$BUILD_JOBS" >"$BUILD/build.log" 2>&1 || rc=$?
    kill "$HEARTBEAT" 2>/dev/null || true
    wait "$HEARTBEAT" 2>/dev/null || true
    HEARTBEAT=""
    if [ "$rc" != 0 ]; then
        tail -n 25 "$BUILD/build.log"
        if grep -qE 'Killed|internal compiler error|virtual memory exhausted|Cannot allocate memory' "$BUILD/build.log"; then
            echo "The compiler ran out of memory. Try:  sudo SONA_BUILD_JOBS=1 bash server/install.sh  (or add swap)."
        fi
        die "build failed; nothing was changed on this system"
    fi
    echo "    Compiled in $(( SECONDS - start )) s."
    NEWBIN="$BUILD/telsiz-server"
fi
[ -x "$NEWBIN" ] || die "server binary missing"
"$NEWBIN" --version >/dev/null || die "the new binary does not run; nothing was changed"

# ---------------------------------------------------------------- files
echo "==> [3/6] System user, folders and programs"
if [ "$SKIP" != 1 ]; then
    id telsiz >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin telsiz
fi
mkdir -p "$DATA" "$ETC" "$BINDIR"
own -R telsiz:telsiz "$DATA"
chmod 750 "$DATA"
[ "$FRESH" = 0 ] || : > "$MARKER"
[ "$SKIP" = 1 ] || systemctl stop telsiz 2>/dev/null || true
[ ! -x "$BIN" ] || cp -f "$BIN" "$BIN.previous"
install -m 755 "$NEWBIN" "$BIN"
install -m 755 "$SRC/server/telsiz-admin.sh" "$BINDIR/telsiz-admin"
install -m 755 "$SRC/server/telsiz-cert.sh" "$BINDIR/telsiz-cert"
ln -sf telsiz-admin "$BINDIR/sona-admin"
# Sona names; the technical ids (service, user, /etc and /var paths) stay for existing installations
ln -sf telsiz-server "$BINDIR/sona-server"
ln -sf telsiz-cert "$BINDIR/sona-cert"
[ "$PRESENTATION" != 1 ] || install -m 755 "$SRC/server/optional/presentation/sunum-tani.sh" "$BINDIR/sona-sunum-tani"

# Bundled activities: only the bundled folders are updated; activities you added are never touched
activity_dirs=("$SRC/server/activities"/*/)
[ "$PRESENTATION" != 1 ] || activity_dirs+=("$SRC/server/optional/presentation"/*/)
mkdir -p "$DATA/activities"
for d in "${activity_dirs[@]}"; do
    [ -f "$d/activity.conf" ] || continue
    name="$(basename "$d")"
    # A package removed in the admin panel (tombstone) is not brought back by an update
    if grep -qxF "$name" "$DATA/activities/.removed" 2>/dev/null; then echo "    activity: $name (removed earlier, skipped)"; continue; fi
    rm -rf "$DATA/activities/$name"
    cp -r "$d" "$DATA/activities/$name"
    echo "    activity: $name"
done
own -R telsiz:telsiz "$DATA/activities"
if [ "$PRESENTATION" != 1 ] && [ -d "$DATA/activities/sunum" ]; then
    echo "    NOTE: presentation conversion is now optional. To keep using it:"
    echo "          sudo SONA_ENABLE_PRESENTATION=1 bash server/install.sh"
fi

# ---------------------------------------------------------------- configuration and TLS
echo "==> [4/6] Configuration and TLS certificate"
if [ -f "$CONF" ]; then
    echo "    Keeping the existing configuration: $CONF"
else
    write_config
    [ -z "$PUBLIC_ADDRESS" ] || printf '%s\n' "$PUBLIC_ADDRESS" > "$ETC/public-address"
fi
own root:telsiz "$CONF"
chmod 640 "$CONF"
PORT="$(sed -n -E 's/^[[:space:]]*port[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "$CONF" | head -1)"
PORT="${PORT:-7777}"
PUBLIC_ADDRESS="$(head -1 "$ETC/public-address" 2>/dev/null || true)"

# An existing key is NEVER regenerated: a new fingerprint would make clients refuse to connect.
if ! grep -qE '^\s*tls_(cert|key)\s*=' "$CONF"; then
    if [ ! -e "$ETC/tls.crt" ] && [ ! -e "$ETC/tls.key" ]; then
        SANS=()
        if [ "$SKIP" != 1 ]; then for ip in $(hostname -I); do SANS+=(--san "$ip"); done; fi
        [ -z "$PUBLIC_ADDRESS" ] || SANS+=(--san "$PUBLIC_ADDRESS")
        "$BIN" -c "$CONF" --gen-cert "${SANS[@]}" >/dev/null || die "could not create the TLS certificate"
        echo "    TLS key and certificate created: $ETC/tls.key, tls.crt"
    fi
    own telsiz:telsiz "$ETC/tls.key"
    chmod 600 "$ETC/tls.key"
    chmod 644 "$ETC/tls.crt"
fi

# ---------------------------------------------------------------- owner account
echo "==> [5/6] Administrator account"
OWNER_STATE=""
if run_as --admin-has-owner; then
    OWNER_STATE="kept"
    echo "    An owner account already exists; it is not changed."
    ADMIN_PW=""
else
    if [ -z "$ADMIN_PW" ]; then
        if [ "$INTERACTIVE" = 1 ] || [ -n "${SONA_ADMIN_PASSWORD_FILE:-}" ]; then
            echo "    This server has no owner account yet."
            ask_admin
        fi
    fi
    if [ -n "$ADMIN_PW" ]; then
        # the password travels through a pipe written by a shell builtin: never in argv, environment or files
        printf '%s\n' "$ADMIN_PW" | run_as --admin-add "$ADMIN_USER" --role owner >/dev/null \
            || die "could not create the owner account; setup is not complete (run it again)"
        ADMIN_PW=""
        run_as --admin-has-owner || die "the owner account was not saved; setup is not complete"
        chmod 600 "$DATA/admins.tsv"
        OWNER_STATE="created"
    else
        [ "$FRESH" = 0 ] || die "no owner account; setup is not complete"
        echo "    No owner account. Create one with:  sudo sona-admin add-admin <name> owner"
    fi
fi
rm -f "$MARKER"

# ---------------------------------------------------------------- service and firewall
echo "==> [6/6] Service"
if [ "$SKIP" != 1 ]; then
    cat > /etc/sysctl.d/99-telsiz.conf <<EOF
net.core.rmem_max = 8388608
net.core.wmem_max = 8388608
EOF
    sysctl -q -p /etc/sysctl.d/99-telsiz.conf || true
    cat > /etc/systemd/system/telsiz.service <<EOF
[Unit]
Description=Sona Server (voice chat and screen sharing)
After=network-online.target
Wants=network-online.target
# Never give up restarting after repeated crashes (default: stops after 5 tries in 10 s)
StartLimitIntervalSec=0

[Service]
Type=simple
User=telsiz
Group=telsiz
ExecStart=/usr/local/bin/telsiz-server -c $CONF
Restart=always
RestartSec=2
LimitNOFILE=65536
Nice=-5
NoNewPrivileges=true
UMask=0027
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
ReadWritePaths=$DATA

[Install]
WantedBy=multi-user.target
EOF
    systemctl daemon-reload
    systemctl enable --now telsiz
    sleep 1
    if command -v ufw >/dev/null 2>&1; then
        ufw allow OpenSSH >/dev/null || ufw allow 22/tcp >/dev/null
        ufw allow "${PORT}/tcp" >/dev/null
        ufw allow "${PORT}/udp" >/dev/null
        if ufw status | grep -q "Status: active"; then
            echo "    ufw is active: opened ${PORT}/tcp and ${PORT}/udp"
        else
            echo "    ufw rules added (ufw is currently OFF)"
        fi
    fi
    systemctl is-active --quiet telsiz || die "the service did not start: sudo journalctl -u telsiz -n 50 --no-pager"
    timeout 5 bash -c "exec 3<>/dev/tcp/127.0.0.1/${PORT}" 2>/dev/null \
        || echo "    WARNING: no answer on 127.0.0.1:${PORT} (check 'bind' and the log)"
fi

if [ "$FRESH" = 1 ] && [ "$TLS_MODE" != self-signed ]; then
    kind=ip
    [ "$TLS_MODE" != domain ] || kind=alan
    echo "    Requesting a Let's Encrypt certificate..."
    if [ "$SKIP" = 1 ] || ! "$BINDIR/telsiz-cert" al "$kind" "$PUBLIC_ADDRESS" $ACME_EMAIL; then
        echo "    WARNING: no trusted certificate was obtained. The server keeps its self-signed certificate."
        echo "             Retry later with:  sudo sona-admin get-certificate $TLS_MODE $PUBLIC_ADDRESS"
    fi
fi

# ---------------------------------------------------------------- connection file and summary
CONNECTION=""
if [ -n "$PUBLIC_ADDRESS" ]; then
    CONNECTION="$(SONA_ROOT="$ROOT" SONA_SKIP_SYSTEM="$SKIP" "$BINDIR/telsiz-admin" export-connection | sed -n 's/^Connection file: //p')" \
        || CONNECTION=""
fi

# A generated access password may be shown once, on the controlling terminal only: never on stdout, stderr or a log
offer_generated_password() {
    local answer=""
    [ "$INTERACTIVE" = 1 ] && [ "$GENERATED_PW" = 1 ] || return 0
    { : >/dev/tty; } 2>/dev/null || return 0
    printf ' Show the generated access password once on this screen? [y/N] ' >/dev/tty
    IFS= read -r -t 120 answer </dev/tty || { answer=""; echo >/dev/tty; }
    case "$answer" in
        y|Y|yes|YES) printf '   Access password: %s\n   Anyone who can see this screen or its scrollback can read it.\n' \
                         "$SERVER_PW" >/dev/tty ;;
    esac
}

echo
echo "================================================================"
echo " Sona Server is ready"
[ -z "$PUBLIC_ADDRESS" ] || echo "   Address            : ${PUBLIC_ADDRESS}:${PORT}"
"$BIN" -c "$CONF" --fingerprint | sed -n 's/^fingerprint[^:]*: /   TLS fingerprint    : /p'
if [ "$GENERATED_PW" = 1 ]; then
    echo "   Access password    : generated; only root can read it:  sudo grep '^password' $CONF"
else
    echo "   Access password    : in $CONF"
fi
if [ "$OWNER_STATE" = created ]; then
    echo "   Administrator      : $ADMIN_USER"
    echo "   Administrator role : Owner"
    echo "   Provisioning       : Successful"
fi
if [ -n "$CONNECTION" ]; then
    echo "   Connection file    : $CONNECTION"
    echo
    echo " Send the connection file to your users over a channel you trust, and tell them"
    echo " the access password separately. They open the file with Sona."
else
    echo "   Connection file    : sudo sona-admin export-connection --address <host or IP>"
fi
echo " To manage the server, connect with Sona and open the administration panel."
echo " Reachability from the internet was not tested: open ${PORT}/tcp and ${PORT}/udp on your router or cloud firewall."
echo "   Logs       : sudo journalctl -u telsiz -f"
echo "   Management : sudo sona-admin"
echo "================================================================"
offer_generated_password
