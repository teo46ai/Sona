#!/bin/bash
# =============================================================================
#  telsiz-admin (sona-admin) - Sona Server management
#  Usage: sudo sona-admin <command>
# =============================================================================
ROOT="${SONA_ROOT:-}"                                  # test prefix; empty on a real server
CONF="$ROOT/etc/telsiz/server.conf"
BIN="${SONA_BIN:-$ROOT/usr/local/bin/telsiz-server}"
CERT_TOOL="$ROOT/usr/local/bin/telsiz-cert"

usage() {
    cat <<'USAGE'
Sona Server management - usage: sudo sona-admin <command>   (old name: telsiz-admin)

  status                     service state, online users, disk usage
  logs [N]                   last N log lines (default 50)
  follow                     follow the log (Ctrl+C to stop)
  restart                    restart the server
  users                      list registered accounts
  release <name>             drop the device binding of a name (sign in from a new computer)
  delete-user <name>         delete an account completely
  password                   change the server access password
  export-connection [--address <host or IP>] [--out <dir>]
                             create the .sona connection file to share with your users
  fingerprint                show the TLS fingerprint
  add-admin <name> [owner|moderator]
                             create an administrator (the password is asked; the first one must be an owner)
  change-admin-password <name>
  list-admins
  disable-admin <name> | enable-admin <name> | remove-admin <name>
  get-certificate domain <name> [email]
                             trusted Let's Encrypt certificate for a domain (needs DNS and 80/TCP)
  get-certificate ip <public-ip> [email]
                             Let's Encrypt IP certificate (6 days, certbot >= 5.4; not verified by us)
  renew-certificate          renew the self-signed certificate with the same key (fingerprint unchanged)
  certificate-status         expiry date and renewal timer
  revert-certificate         go back to the self-signed certificate
  reset                      DELETE ALL data: messages, users, files, rooms
  activities                 list activity packages
  install-activity <source> [id]
                             install or update an activity: folder, .tar.gz, .zip or - (tar.gz from stdin)
  remove-activity <id>
  remove-activity-data <id>  delete the stored data of an activity

The older Turkish command names (durum, yonetici-ekle, sifre, etkinlik-kur, ...) still work.
USAGE
    exit 1
}

SKIP="${SONA_SKIP_SYSTEM:-0}"
[ "$SKIP" = 1 ] || [ "$(id -u)" -eq 0 ] || { echo "This command needs administrator rights:  sudo sona-admin $*"; exit 1; }
[ -x "$BIN" ] || { echo "Sona Server not found ($BIN). Run server/install.sh first."; exit 1; }

run_as() { if [ "$SKIP" = 1 ]; then "$BIN" -c "$CONF" "$@"; else runuser -u telsiz -- "$BIN" -c "$CONF" "$@"; fi; }
DATA="$(grep -E '^\s*data_dir\s*=' "$CONF" 2>/dev/null | head -1 | sed -E 's/^[^=]*=\s*//')"
DATA="${DATA:-/var/lib/telsiz}"

# Rewrites the password line with shell builtins only, so the password never appears in a process argument
set_server_password() {
    local line found=0 tmp
    tmp="$(mktemp "$CONF.XXXXXX")" || return 1
    while IFS= read -r line || [ -n "$line" ]; do
        if [[ "$line" =~ ^[[:space:]]*password[[:space:]]*= ]]; then printf 'password = %s\n' "$1"; found=1
        else printf '%s\n' "$line"; fi
    done < "$CONF" > "$tmp"
    [ "$found" = 1 ] || printf 'password = %s\n' "$1" >> "$tmp"
    chown --reference="$CONF" "$tmp" && chmod --reference="$CONF" "$tmp" && mv -f "$tmp" "$CONF" || { rm -f "$tmp"; return 1; }
}

# Writes the connection file into a directory without following a planted symlink.
export_connection() {
    local address="" out="" owner="" json name tmp target
    while [ $# -gt 0 ]; do
        case "$1" in
            --address) address="${2:-}"; shift 2 || usage ;;
            --out) out="${2:-}"; shift 2 || usage ;;
            *) usage ;;
        esac
    done
    [ -n "$address" ] || address="$(head -1 "$ROOT/etc/telsiz/public-address" 2>/dev/null)"
    [ -n "$address" ] || { echo "No public address is stored. Use: sona-admin export-connection --address <host or IP>"; exit 1; }
    if [ -z "$out" ]; then
        if [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != root ]; then
            owner="$SUDO_USER"; out="$(getent passwd "$SUDO_USER" | cut -d: -f6)"
        fi
        [ -n "$out" ] || out="${HOME:-/root}"
    fi
    [ -d "$out" ] || { echo "ERROR: not a directory: $out"; exit 1; }
    json="$("$BIN" -c "$CONF" --export-connection - --address "$address")" || exit 1
    name="$(printf '%s\n' "$json" | sed -n 's/^  "name": "\(.*\)",$/\1/p' | LC_ALL=C tr -cd 'A-Za-z0-9 _-' | tr ' ' '-' | cut -c1-40)"
    name="${name#-}"
    [ -n "$name" ] || name="sona-server"
    target="$out/$name.sona"
    tmp="$(mktemp "$out/.sona.XXXXXX")" || exit 1
    printf '%s\n' "$json" > "$tmp" && chmod 644 "$tmp" || { rm -f "$tmp"; exit 1; }
    [ -z "$owner" ] || chown -h "$owner" "$tmp" 2>/dev/null
    mv -f -T "$tmp" "$target" || { rm -f "$tmp"; exit 1; }
    echo "Connection file: $target"
}

case "$1" in
    durum|status)
        systemctl status telsiz --no-pager -n 0
        echo
        echo "Data: $DATA  ($(du -sh "$DATA" 2>/dev/null | cut -f1))"
        echo "Recent connections:"
        journalctl -u telsiz -n 400 --no-pager -o cat | grep -E "^\[.*\] (\+|-) " | tail -n 8
        ;;
    kayit|logs)
        journalctl -u telsiz -n "${2:-50}" --no-pager -o cat
        ;;
    izle|follow)
        journalctl -u telsiz -f -o cat
        ;;
    yeniden|restart)
        systemctl restart telsiz && echo "Server restarted."
        ;;
    kullanicilar|users)
        run_as --list-users
        ;;
    export-connection|baglanti-dosyasi)
        shift; export_connection "$@"
        ;;
    parmakizi|fingerprint)
        run_as --fingerprint
        ;;
    sertifika-yenile|renew-cert|renew-certificate)
        SANS=()
        for ip in $(hostname -I); do SANS+=(--san "$ip"); done
        "$BIN" -c "$CONF" --renew-cert "${SANS[@]}" && systemctl kill -s HUP telsiz && echo "Certificate reloaded (connections stayed up)."
        ;;
    sertifika-al|cert-get|get-certificate)
        shift
        [ "${1:-}" != domain ] || { shift; set -- alan "$@"; }
        exec "$CERT_TOOL" al "$@"
        ;;
    sertifika-durum|cert-status|certificate-status)
        exec "$CERT_TOOL" durum
        ;;
    sertifika-geri-al|cert-revert|revert-certificate)
        exec "$CERT_TOOL" geri-al
        ;;
    yonetici-ekle|admin-add|add-admin)
        [ -n "$2" ] || usage
        run_as --admin-add "$2" --role "${3:-owner}"
        ;;
    yonetici-sifre|admin-passwd|change-admin-password)
        [ -n "$2" ] || usage
        run_as --admin-passwd "$2"
        ;;
    yonetici-liste|admin-list|list-admins)
        run_as --admin-list
        ;;
    yonetici-kapat|admin-disable|disable-admin)
        [ -n "$2" ] || usage
        run_as --admin-disable "$2"
        ;;
    yonetici-ac|admin-enable|enable-admin)
        [ -n "$2" ] || usage
        run_as --admin-enable "$2"
        ;;
    yonetici-sil|admin-remove|remove-admin)
        [ -n "$2" ] || usage
        run_as --admin-remove "$2"
        ;;
    serbest|release)
        [ -n "$2" ] || usage
        systemctl stop telsiz
        run_as --release-user "$2"
        systemctl start telsiz
        ;;
    hesap-sil|delete-user)
        [ -n "$2" ] || usage
        read -r -p "Delete account '$2'? (y/n): " a
        case "$a" in y|Y|e|E) ;; *) echo "Cancelled."; exit 1 ;; esac
        systemctl stop telsiz
        run_as --delete-user "$2"
        systemctl start telsiz
        ;;
    sifre|password)
        IFS= read -r -s -p "New server password: " p1; echo
        IFS= read -r -s -p "Repeat: " p2; echo
        [ -n "$p1" ] && [ "$p1" = "$p2" ] || { echo "Passwords are empty or do not match."; exit 1; }
        case "$p1" in *'#'*|" "*|*" ") echo "The password cannot contain # or start or end with a space."; exit 1 ;; esac
        set_server_password "$p1" || { echo "ERROR: could not write $CONF"; exit 1; }
        # The admin panel may have written the password to panel.conf (it overrides server.conf): drop the old value
        [ -f "$DATA/panel.conf" ] && sed -i -E '/^\s*password\s*=/d' "$DATA/panel.conf"
        systemctl restart telsiz && echo "Password changed and server restarted. Everyone must use the new password."
        ;;
    sifirla|reset)
        echo "WARNING: ALL data in $DATA will be permanently deleted:"
        echo "  messages, direct messages, files, user accounts, profiles and rooms."
        echo "  (Configuration and server password are kept.)"
        read -r -p "Type RESET in capitals to confirm: " a
        [ "$a" = "RESET" ] || [ "$a" = "SIFIRLA" ] || { echo "Cancelled."; exit 1; }
        systemctl stop telsiz
        if run_as --reset --yes; then
            systemctl start telsiz
            echo "Server was reset and restarted (fresh state)."
        else
            systemctl start telsiz
            echo "ERROR: reset failed."
            exit 1
        fi
        ;;
    etkinlik-kur|activity-install|install-activity)
        [ -n "$2" ] || usage
        A="$DATA/activities"
        T="$(mktemp -d)"
        trap 'rm -rf "$T"' EXIT
        case "$2" in
            -)        tar -xzf - -C "$T" || { echo "ERROR: cannot unpack (expected .tar.gz)"; exit 1; } ;;
            *.zip)    command -v unzip >/dev/null || apt-get install -y -qq unzip >/dev/null
                      unzip -q "$2" -d "$T" || { echo "ERROR: cannot unpack zip"; exit 1; } ;;
            *)        if [ -d "$2" ]; then cp -r "$2" "$T/"
                      elif [ -f "$2" ]; then tar -xzf "$2" -C "$T" || { echo "ERROR: cannot unpack archive"; exit 1; }
                      else echo "ERROR: '$2' not found"; exit 1; fi ;;
        esac
        mapfile -t CONFS < <(find "$T" -maxdepth 3 -name activity.conf -type f -not -path '*/__MACOSX/*' -not -path '*/.*')
        [ "${#CONFS[@]}" -eq 1 ] || { echo "ERROR: the package needs exactly one activity.conf (found: ${#CONFS[@]})"; exit 1; }
        P="$(dirname "${CONFS[0]}")"
        ID="${3:-$(basename "$P")}"
        [ "$P" = "$T" ] && [ -z "$3" ] && { echo "ERROR: no folder in the archive; give the id: sona-admin install-activity <archive> <id>"; exit 1; }
        [[ "$ID" =~ ^[a-z0-9_-]{1,32}$ ]] || { echo "ERROR: invalid id '$ID' (lowercase letters, digits, - and _; at most 32)"; exit 1; }
        ENTRY="$(grep -E '^\s*entry\s*=' "$P/activity.conf" | head -1 | sed -E 's/^[^=]*=\s*//' | tr -d '\r' | sed -E 's/\s+#.*$//; s/\s+$//')"
        ENTRY="${ENTRY:-main.qml}"
        [ -f "$P/$ENTRY" ] || { echo "ERROR: entry file '$ENTRY' is not in the package"; exit 1; }
        NFILES="$(find "$P" -type f -not -path '*/.*' | wc -l)"
        TOTAL="$(find "$P" -type f -not -path '*/.*' -printf '%s\n' | awk '{s+=$1} END {print s+0}')"
        BIG="$(find "$P" -type f -not -path '*/.*' -size +8M | head -1)"
        [ "$NFILES" -le 256 ] || { echo "ERROR: at most 256 files are allowed ($NFILES)"; exit 1; }
        [ -z "$BIG" ] || { echo "ERROR: file larger than 8 MB: ${BIG#$P/}"; exit 1; }
        [ "$TOTAL" -le 33554432 ] || { echo "ERROR: package larger than 32 MB ($((TOTAL / 1048576)) MB)"; exit 1; }
        mkdir -p "$A"
        rm -rf "$A/.$ID.new" "$A/.$ID.old"
        cp -r "$P" "$A/.$ID.new"
        find "$A/.$ID.new" -name '.*' -not -name ".$ID.new" -exec rm -rf {} + 2>/dev/null
        chown -R telsiz:telsiz "$A/.$ID.new"
        chmod -R u=rwX,go=rX "$A/.$ID.new"
        [ -d "$A/$ID" ] && { mv "$A/$ID" "$A/.$ID.old"; WAS="updated"; } || WAS="installed"
        mv "$A/.$ID.new" "$A/$ID"
        rm -rf "$A/.$ID.old"
        NAME="$(grep -E '^\s*name\s*=' "$A/$ID/activity.conf" | head -1 | sed -E 's/^[^=]*=\s*//; s/\s+#.*$//' | tr -d '\r')"
        echo "OK: '${NAME:-$ID}' ($ID) $WAS - $NFILES files, $((TOTAL / 1024)) KB"
        echo "It appears in the Sona activity list within seconds (no restart needed)."
        echo "If the activity is running: end and start it again, or load the new version with the reload button."
        ;;
    etkinlik-sil|activity-remove|remove-activity)
        [[ "$2" =~ ^[a-z0-9_-]{1,32}$ ]] || usage
        [ -d "$DATA/activities/$2" ] || { echo "No activity named '$2'"; exit 1; }
        rm -rf "$DATA/activities/$2" && echo "'$2' removed. (Its stored data is kept; delete with: sona-admin remove-activity-data $2)"
        ;;
    etkinlik-veri-sil|activity-data-remove|remove-activity-data)
        [[ "$2" =~ ^[a-z0-9_-]{1,32}$ ]] || usage
        rm -f "$DATA/activity-data/$2.tsv" && echo "Stored data of '$2' deleted (end the activity first if it is running)."
        ;;
    etkinlikler|activities)
        A="$DATA/activities"
        echo "Activity folder: $A"
        echo "Install or update: sona-admin install-activity <folder|archive.tar.gz|archive.zip>"
        echo "No server restart is needed."
        echo
        found=0
        for d in "$A"/*/; do
            [ -f "$d/activity.conf" ] || continue
            found=1
            n="$(grep -E '^\s*name\s*=' "$d/activity.conf" | head -1 | sed -E 's/^[^=]*=\s*//; s/\s+#.*$//' | tr -d '\r')"
            printf "  %-20s %-28s %s\n" "$(basename "$d")" "${n:-?}" "$(du -sh "$d" | cut -f1)"
        done
        [ "$found" = 1 ] || echo "  (no activities)"
        ;;
    *)
        usage
        ;;
esac
