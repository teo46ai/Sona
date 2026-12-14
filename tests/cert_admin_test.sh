#!/bin/bash
# telsiz-cert.sh test: with a FAKE certbot (NO real Let's Encrypt call, no network, no root).
# Use: bash tests/cert_admin_test.sh <repo-root> <work-dir>
set -u
SRC="$1"; W="$2"
rm -rf "$W"; mkdir -p "$W/etc" "$W/bin" "$W/live"
fail=0
ok()  { echo "  OK   $1"; }
bad() { echo "  FAIL $1"; fail=$((fail+1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

# --- fake certbot: records its arguments, writes a certificate into the live directory, runs the deploy hook
cat > "$W/bin/certbot" <<'EOF'
#!/bin/bash
if [ "${1:-}" = "--version" ]; then echo "certbot ${FAKE_CERTBOT_VER:-5.4.0}"; exit 0; fi
echo "$@" >> "$FAKE_LOG"
[ "${FAKE_FAIL:-0}" = 1 ] && { echo "fake error" >&2; exit 1; }
L="$FAKE_LIVE/x"; mkdir -p "$L"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 30 \
    -keyout "$L/privkey.pem" -out "$L/fullchain.pem" -subj "/CN=sahte" -addext "subjectAltName=DNS:ses.example.test" 2>/dev/null
hook=""; prev=""
for a in "$@"; do [ "$prev" = "--deploy-hook" ] && hook="$a"; prev="$a"; done
RENEWED_LINEAGE="$L" bash -c "$hook"
EOF
chmod +x "$W/bin/certbot"

export TELSIZ_CERT_DIR="$W/etc" TELSIZ_CERTBOT="$W/bin/certbot" TELSIZ_SKIP_SYSTEM=1
export TELSIZ_CERT_SELF="bash $SRC/server/telsiz-cert.sh" TELSIZ_RELOAD_CMD="touch $W/reloaded"
export FAKE_LOG="$W/certbot.log" FAKE_LIVE="$W/live"
T="bash $SRC/server/telsiz-cert.sh"

# start: self-signed pair
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 30 -keyout "$W/etc/tls.key" \
    -out "$W/etc/tls.crt" -subj "/CN=eski" 2>/dev/null
cp "$W/etc/tls.crt" "$W/orig.crt"

# --- input validation (certbot must not be called)
$T al alan "kötü ad;rm" >/dev/null 2>&1; check "invalid domain name is rejected" "[ \$? -ne 0 ] && [ ! -s $FAKE_LOG ]"
$T al alan localhost >/dev/null 2>&1;     check "name without a dot is rejected" "[ \$? -ne 0 ] && [ ! -s $FAKE_LOG ]"
for ip in 10.0.0.5 192.168.1.2 127.0.0.1 172.20.0.1 169.254.1.1 100.64.0.1 ::1 fd00::1 999.1.1.1; do
    $T al ip "$ip" >/dev/null 2>&1; check "private/invalid IP is rejected: $ip" "[ \$? -ne 0 ] && [ ! -s $FAKE_LOG ]"
done
$T al alan ses.example.test "bozuk-eposta" >/dev/null 2>&1; check "invalid e-mail is rejected" "[ \$? -ne 0 ] && [ ! -s $FAKE_LOG ]"
FAKE_CERTBOT_VER=2.9.0 $T al ip 203.0.113.7 >/dev/null 2>&1
check "IP certificate with an old certbot is rejected (version check)" "[ \$? -ne 0 ] && [ ! -s $FAKE_LOG ]"
check "files were not touched for rejected input" "cmp -s $W/etc/tls.crt $W/orig.crt"

# --- failing certbot: the existing certificate is kept
FAKE_FAIL=1 $T al alan ses.example.test a@example.com >/dev/null 2>&1
check "the command fails when certbot fails" "[ \$? -ne 0 ]"
check "the existing certificate is unchanged when certbot fails" "cmp -s $W/etc/tls.crt $W/orig.crt"

# --- domain name: successful flow
rm -f "$FAKE_LOG" "$W/reloaded"
$T al alan ses.example.test a@example.com >"$W/out.txt" 2>&1; check "get domain succeeds" "[ \$? -eq 0 ]"
check "alan: --standalone ve --key-type ecdsa ve -d" "grep -q -- '--standalone' $FAKE_LOG && grep -q -- '--key-type ecdsa' $FAKE_LOG && grep -q -- '-d ses.example.test' $FAKE_LOG"
check "domain: the shortlived profile is NOT requested" "! grep -q shortlived $FAKE_LOG"
check "alan: deploy-hook verildi" "grep -q -- '--deploy-hook' $FAKE_LOG"
check "deploy: tls.crt yenilendi" "! cmp -s $W/etc/tls.crt $W/orig.crt && openssl x509 -in $W/etc/tls.crt -noout -subject | grep -q sahte"
check "deploy: tls.key matches the certificate" "[ \"\$(openssl x509 -in $W/etc/tls.crt -noout -pubkey)\" = \"\$(openssl pkey -in $W/etc/tls.key -pubout)\" ]"
check "deploy: anahtar 0600" "[ \"\$(stat -c %a $W/etc/tls.key)\" = 600 ]"
check "deploy: reload requested" "[ -f $W/reloaded ]"
check "deploy: self-signed backed up" "cmp -s $W/etc/tls.selfsigned.crt $W/orig.crt && [ \"\$(stat -c %a $W/etc/tls.selfsigned.key)\" = 600 ]"

# --- IP: profile and flag
rm -f "$FAKE_LOG"
$T al ip 203.0.113.7 >"$W/out2.txt" 2>&1; check "get ip (certbot 5.4.0) succeeds" "[ \$? -eq 0 ]"
check "ip: --ip-address ve --preferred-profile shortlived" "grep -q -- '--ip-address 203.0.113.7' $FAKE_LOG && grep -q -- '--preferred-profile shortlived' $FAKE_LOG"
check "ip: registration without e-mail flag" "grep -q -- '--register-unsafely-without-email' $FAKE_LOG"
check "a second deploy did not overwrite the backup" "cmp -s $W/etc/tls.selfsigned.crt $W/orig.crt"

# --- durum
$T durum >"$W/durum.txt" 2>&1; check "status: reports a valid certificate" "grep -q 'expires' $W/durum.txt && grep -q 'status      : valid' $W/durum.txt"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 -keyout "$W/k2" -out "$W/c2" -subj /CN=kisa 2>/dev/null
cp "$W/etc/tls.crt" "$W/keep.crt"; cp "$W/c2" "$W/etc/tls.crt"
$T durum >"$W/durum2.txt" 2>&1; check "status: warns when less than 48 hours remain" "grep -q 'WARNING' $W/durum2.txt"
cp "$W/keep.crt" "$W/etc/tls.crt"

# --- geri al
rm -f "$W/reloaded"
$T geri-al >/dev/null 2>&1; check "revert succeeds" "[ \$? -eq 0 ]"
check "revert: old certificate and reload" "cmp -s $W/etc/tls.crt $W/orig.crt && [ -f $W/reloaded ]"
rm -f "$W/etc/tls.selfsigned.crt"
$T geri-al >/dev/null 2>&1; check "revert fails when there is no backup" "[ \$? -ne 0 ]"

# --- English forms
rm -f "$FAKE_LOG"
$T get domain ses.example.test >/dev/null 2>&1; check "get domain (English form)" "[ \$? -eq 0 ] && grep -q -- '-d ses.example.test' $FAKE_LOG"
$T status >/dev/null 2>&1;  check "status (English form)" "[ \$? -eq 0 ]"
$T revert >/dev/null 2>&1;  check "revert (English form)" "[ \$? -eq 0 ]"

# --- deploy in the wrong environment
RENEWED_LINEAGE=/yok $T deploy >/dev/null 2>&1; check "deploy rejects an invalid live directory" "[ \$? -ne 0 ]"

echo "RESULT: $([ $fail -eq 0 ] && echo PASSED || echo FAILED) ($fail errors)"
exit $((fail > 0))
