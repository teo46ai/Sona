#!/bin/bash
# =============================================================================
#  telsiz-cert — obtain, renew and deploy a trusted (CA) TLS certificate
#  Usage (short form: sudo sona-admin get-certificate ...):
#    telsiz-cert get domain <name> [e-mail]     Let's Encrypt certificate for a domain name
#    telsiz-cert get ip <public-ip> [e-mail]    Let's Encrypt certificate for an IP address (6 days, shortlived)
#    telsiz-cert status                         certificate expiry, renewal timer
#    telsiz-cert revert                         back to the self-signed certificate (old fingerprint again)
#    telsiz-cert deploy                         (certbot deploy hook; not run by hand)
#  Turkish forms still work: al alan|ip, durum, geri-al
#
#  Users connect with such a certificate without typing a fingerprint. Obtaining one needs the network:
#  80/TCP must be reachable from the internet and free while certbot runs. The self-signed key is kept.
#  Test environment variables: TELSIZ_CERT_DIR, TELSIZ_CERTBOT, TELSIZ_RELOAD_CMD, TELSIZ_SKIP_SYSTEM=1
# =============================================================================
set -uo pipefail

DIR="${TELSIZ_CERT_DIR:-/etc/telsiz}"
CERTBOT="${TELSIZ_CERTBOT:-certbot}"
RELOAD_CMD="${TELSIZ_RELOAD_CMD:-systemctl kill -s HUP telsiz}"
SELF="${TELSIZ_CERT_SELF:-/usr/local/bin/telsiz-cert}"
OWNER="${TELSIZ_CERT_OWNER:-telsiz:telsiz}"
MIN_CERTBOT_IP="5.4.0"

die() { echo "ERROR: $*" >&2; exit 1; }

# a >= b (version comparison)
version_ge() { [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -1)" = "$2" ]; }

valid_host() {
    local h="$1"
    [[ "$h" == *.* ]] && [[ "$h" =~ ^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$ ]] && [[ "$h" != *..* ]]
}

# A CA issues nothing for addresses that are not public (private, local, link-local)
public_ip() {
    local ip="$1"
    if [[ "$ip" =~ ^([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})$ ]]; then
        local a=${BASH_REMATCH[1]} b=${BASH_REMATCH[2]} c=${BASH_REMATCH[3]} d=${BASH_REMATCH[4]}
        for o in "$a" "$b" "$c" "$d"; do [ "$o" -le 255 ] || return 1; done
        [ "$a" -eq 0 ] || [ "$a" -eq 10 ] || [ "$a" -eq 127 ] && return 1
        [ "$a" -eq 169 ] && [ "$b" -eq 254 ] && return 1
        [ "$a" -eq 172 ] && [ "$b" -ge 16 ] && [ "$b" -le 31 ] && return 1
        [ "$a" -eq 192 ] && [ "$b" -eq 168 ] && return 1
        [ "$a" -eq 100 ] && [ "$b" -ge 64 ] && [ "$b" -le 127 ] && return 1
        [ "$a" -ge 224 ] && return 1
        return 0
    fi
    if [[ "$ip" == *:* ]] && [[ "$ip" =~ ^[0-9A-Fa-f:]+$ ]]; then
        local l="${ip,,}"
        [[ "$l" == ::1 || "$l" == ::  || "$l" == fe8* || "$l" == fe9* || "$l" == fea* || "$l" == feb* \
           || "$l" == fc* || "$l" == fd* ]] && return 1
        return 0
    fi
    return 1
}

valid_email() { [ -z "$1" ] || [[ "$1" =~ ^[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}$ ]]; }

# Back up the current self-signed pair once (for "revert")
backup_self_signed() {
    if [ -f "$DIR/tls.crt" ] && [ -f "$DIR/tls.key" ] && [ ! -f "$DIR/tls.selfsigned.crt" ]; then
        cp -p "$DIR/tls.crt" "$DIR/tls.selfsigned.crt"
        cp -p "$DIR/tls.key" "$DIR/tls.selfsigned.key"
        chmod 600 "$DIR/tls.selfsigned.key"
        echo "Self-signed certificate backed up: $DIR/tls.selfsigned.crt ('telsiz-cert revert' restores it)"
    fi
}

# Replace atomically (rename) so the server never sees a partial file
install_file() {   # source target mode
    local tmp="$2.new"
    cp "$1" "$tmp" && chmod "$3" "$tmp" || return 1
    [ "${TELSIZ_SKIP_SYSTEM:-0}" = 1 ] || chown "$OWNER" "$tmp" || return 1
    mv -f "$tmp" "$2"
}

reload_server() {
    if [ "${TELSIZ_SKIP_SYSTEM:-0}" = 1 ] && [ -z "${TELSIZ_RELOAD_CMD:-}" ]; then return 0; fi
    $RELOAD_CMD || echo "WARNING: could not signal the server to reload; it also notices the file change within 5 s." >&2
}

cmd_deploy() {
    local live="${RENEWED_LINEAGE:-}"
    [ -n "$live" ] && [ -f "$live/fullchain.pem" ] && [ -f "$live/privkey.pem" ] || die "invalid RENEWED_LINEAGE (expected to run as a certbot deploy hook)"
    backup_self_signed
    # key first, then certificate; while they do not match the server keeps its old identity
    install_file "$live/privkey.pem" "$DIR/tls.key" 600 || die "could not install the key"
    install_file "$live/fullchain.pem" "$DIR/tls.crt" 644 || die "could not install the certificate"
    reload_server
    echo "Certificate installed and reload requested."
}

cmd_get() {
    local kind="${1:-}" name="${2:-}" email="${3:-}"
    [ "$kind" != alan ] || kind=domain
    [ "$kind" = domain ] || [ "$kind" = ip ] || die "usage: telsiz-cert get domain <name> [e-mail]  |  telsiz-cert get ip <public-ip> [e-mail]"
    [ -n "$name" ] || die "a domain name or IP address is required"
    valid_email "$email" || die "invalid e-mail address"
    command -v "$CERTBOT" >/dev/null 2>&1 || die "certbot not found. For a domain name: sudo apt install certbot. An IP certificate needs certbot >= $MIN_CERTBOT_IP (install with snap or pip)."
    local ver
    ver="$("$CERTBOT" --version 2>&1 | grep -Eo '[0-9]+\.[0-9]+(\.[0-9]+)?' | head -1)"
    local args=(certonly --standalone --non-interactive --agree-tos --key-type ecdsa
                --deploy-hook "$SELF deploy")
    if [ -n "$email" ]; then args+=(-m "$email"); else args+=(--register-unsafely-without-email); fi
    if [ "$kind" = domain ]; then
        valid_host "$name" || die "invalid domain name: $name"
        args+=(-d "$name")
    else
        public_ip "$name" || die "'$name' is not a public IP address (no certificate is issued for private or local ones)"
        [ -n "$ver" ] && version_ge "$ver" "$MIN_CERTBOT_IP" || die "an IP certificate needs certbot >= $MIN_CERTBOT_IP (found: ${ver:-unknown})"
        args+=(--ip-address "$name" --preferred-profile shortlived)
    fi
    # --standalone needs port 80 for itself; a running web server is never stopped or reconfigured
    if [ "${TELSIZ_SKIP_SYSTEM:-0}" != 1 ] && command -v ss >/dev/null 2>&1 && [ -n "$(ss -H -ltn 'sport = :80' 2>/dev/null)" ]; then
        die "port 80 is in use by another program; it is left untouched and the current certificate stays"
    fi
    if [ "${TELSIZ_SKIP_SYSTEM:-0}" != 1 ] && command -v ufw >/dev/null 2>&1; then
        ufw allow 80/tcp >/dev/null 2>&1 && echo "ufw: allowed 80/tcp (certificate validation and renewal)"
    fi
    echo "Requesting a certificate from Let's Encrypt ($kind: $name). 80/TCP must be reachable from the internet."
    "$CERTBOT" "${args[@]}" || die "no certificate obtained (check the DNS record, 80/TCP access and the network). The current certificate was not touched."
    if [ "${TELSIZ_SKIP_SYSTEM:-0}" != 1 ]; then install_renew_timer; fi
    echo "Done. Users can connect to $name without a fingerprint."
}

install_renew_timer() {
    local per="*-*-* 00/12:00:00"
    [ "$kind" = ip ] && per="*-*-* 00/6:00:00"   # 6-day certificate: check often
    cat > /etc/systemd/system/telsiz-cert-renew.service <<EOF
[Unit]
Description=Sona TLS certificate renewal
[Service]
Type=oneshot
ExecStart=$(command -v "$CERTBOT") renew --quiet
EOF
    cat > /etc/systemd/system/telsiz-cert-renew.timer <<EOF
[Unit]
Description=Sona TLS certificate renewal timer
[Timer]
OnCalendar=$per
RandomizedDelaySec=10min
Persistent=true
[Install]
WantedBy=timers.target
EOF
    systemctl daemon-reload && systemctl enable --now telsiz-cert-renew.timer >/dev/null 2>&1 \
        && echo "Renewal timer installed: telsiz-cert-renew.timer ($per)"
}

cmd_status() {
    local crt="$DIR/tls.crt"
    [ -f "$crt" ] || die "$crt does not exist"
    local end days san issuer
    end="$(openssl x509 -in "$crt" -noout -enddate | cut -d= -f2)"
    issuer="$(openssl x509 -in "$crt" -noout -issuer | sed 's/^issuer= *//')"
    san="$(openssl x509 -in "$crt" -noout -ext subjectAltName 2>/dev/null | tail -n +2 | tr -d ' \n')"
    echo "certificate : $crt"
    echo "issuer      : $issuer"
    echo "names       : ${san:-none}"
    echo "expires     : $end"
    if openssl x509 -in "$crt" -noout -checkend 0 >/dev/null; then
        # warn below 48 hours (with 6-day IP certificates a missed renewal soon locks clients out)
        if ! openssl x509 -in "$crt" -noout -checkend 172800 >/dev/null; then
            echo "WARNING: the certificate expires in less than 48 hours; is renewal working? (journalctl -u telsiz-cert-renew)"
        else
            echo "status      : valid"
        fi
    else
        echo "WARNING: the certificate has EXPIRED; clients cannot connect."
        return 2
    fi
    if [ "${TELSIZ_SKIP_SYSTEM:-0}" != 1 ] && command -v systemctl >/dev/null 2>&1; then
        systemctl list-timers --no-pager telsiz-cert-renew.timer 2>/dev/null | sed -n 1,3p
    fi
}

cmd_revert() {
    [ -f "$DIR/tls.selfsigned.crt" ] && [ -f "$DIR/tls.selfsigned.key" ] || die "no backup ($DIR/tls.selfsigned.*)"
    install_file "$DIR/tls.selfsigned.key" "$DIR/tls.key" 600 || die "could not restore the key"
    install_file "$DIR/tls.selfsigned.crt" "$DIR/tls.crt" 644 || die "could not restore the certificate"
    reload_server
    echo "Back on the self-signed certificate; users need its fingerprint again (sudo sona-admin export-connection)."
}

case "${1:-}" in
    get|al)          shift; kind="${1:-}"; [ "$kind" != alan ] || kind=domain; cmd_get "$@" ;;
    status|durum)    cmd_status ;;
    revert|geri-al)  cmd_revert ;;
    deploy)          cmd_deploy ;;
    *)               sed -n '/^# ====/,/^# ====.*$/p' "$0" | sed -n '2,13p' | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
