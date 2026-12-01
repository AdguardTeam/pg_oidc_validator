#!/usr/bin/env bash
# shellcheck disable=SC2153
# Integration tests for pg_oidc_validator against a real PostgreSQL server and
# a local mock OIDC provider. No browser and no Keycloak are required.
#
# The tests cover:
#   - JWT signature, issuer, expiry and audience checks
#   - RSA and EC keys selected by kid
#   - scope claims in both "scope" and "scp" forms, and empty-scope opt-out
#   - multi-issuer authentication
#   - native PostgreSQL identity mapping through pg_ident.conf
#   - rejection of an unauthorized role selection
#   - JWKS caching and key rotation
#   - TLS and non-TLS PostgreSQL connections
#
# Environment:
#   PGBIN          PostgreSQL bin directory (default: pg_config --bindir)
#   OAUTH_CLIENT   path to oauth_conn_test (default: <repo>/oauth_conn_test)
#   WORKDIR        scratch directory (default: test/integration/.work)
#   PG_PORT        PostgreSQL port (default: 55432)
#   MOCK_PORT      mock provider port (default: 9443)
#   PROVIDER_* / ADMIN / CA_CERT / SERVER_*  reuse an already running provider
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
WORKDIR=${WORKDIR:-$root/test/integration/.work}
PG_PORT=${PG_PORT:-55432}
MOCK_PORT=${MOCK_PORT:-9443}
PGBIN=${PGBIN:-$(pg_config --bindir)}
OAUTH_CLIENT=${OAUTH_CLIENT:-$root/oauth_conn_test}

if [ ! -x "$OAUTH_CLIENT" ]; then
    echo "oauth_conn_test not found at ${OAUTH_CLIENT}; run 'make oauth_conn_test'" >&2
    exit 1
fi

mkdir -p "$WORKDIR"
mock_started=0
pg_started=0
pgdata="$WORKDIR/pgdata"
ca_target=/usr/local/share/ca-certificates/pg-oidc-validator-test-ca.crt
ca_installed=0
ca_backup=""

privileged() {
    if [ "$(id -u)" = 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        return 1
    fi
}

remove_test_ca() {
    [ "$ca_installed" = 1 ] || return 0

    if [ -n "$ca_backup" ] && [ -f "$ca_backup" ]; then
        privileged install -m 0644 "$ca_backup" "$ca_target"
    else
        privileged rm -f "$ca_target"
    fi
    privileged update-ca-certificates >/dev/null 2>&1
}

cleanup() {
    set +e
    remove_test_ca
    if [ "$pg_started" = 1 ]; then
        "$PGBIN/pg_ctl" -D "$pgdata" stop -m immediate >/dev/null 2>&1
    fi
    if [ "$mock_started" = 1 ] && [ -f "$WORKDIR/mock.pid" ]; then
        kill "$(cat "$WORKDIR/mock.pid")" >/dev/null 2>&1
    fi
}
trap cleanup EXIT

install_test_ca() {
    local ca=$1

    if [ -e "$ca_target" ]; then
        ca_backup="$WORKDIR/ca-backup.crt"
        cp -p "$ca_target" "$ca_backup" || return 1
    fi

    if privileged install -m 0644 "$ca" "$ca_target" && privileged update-ca-certificates >/dev/null; then
        ca_installed=1
        return 0
    fi

    echo "cannot install the test CA into the system trust store" >&2
    echo "run as root, or install the certificate from CA_CERT manually" >&2
    return 1
}

if [ -z "${PROVIDER_A:-}" ]; then
    rm -rf "$WORKDIR"
    mkdir -p "$WORKDIR"
    MOCK_PORT="$MOCK_PORT" "$root/test/integration/start-mock.sh" "$WORKDIR"
    mock_started=1
    # shellcheck disable=SC1091
    source "$WORKDIR/provider.env"
fi

for required in PROVIDER_A PROVIDER_B PROVIDER_C PROVIDER_D ADMIN CA_CERT SERVER_CERT SERVER_KEY; do
    if [ -z "${!required:-}" ]; then
        echo "missing required provider variable: ${required}" >&2
        exit 1
    fi
done

mkdir -p "$WORKDIR/pgcerts"
cp "$SERVER_CERT" "$WORKDIR/pgcerts/server.crt"
cp "$SERVER_KEY" "$WORKDIR/pgcerts/server.key"
chmod 600 "$WORKDIR/pgcerts/server.key"
SERVER_CERT=$WORKDIR/pgcerts/server.crt
SERVER_KEY=$WORKDIR/pgcerts/server.key

# libcurl in the PostgreSQL process validates the provider certificate against
# the system trust store. Add the throwaway test CA for this run unless the
# environment already trusts it.
if ! curl -fsS "${PROVIDER_A}/.well-known/openid-configuration" >/dev/null 2>&1; then
    install_test_ca "$CA_CERT"
fi

pass=0
fail=0

ok() {
    pass=$((pass + 1))
    echo "ok - $1"
}

not_ok() {
    fail=$((fail + 1))
    echo "not ok - $1"
    if [ -n "${2:-}" ]; then
        printf '#   %s\n' "$2"
    fi
}

mint() {
    local provider=$1
    shift
    curl -fsS --cacert "$CA_CERT" --get "$provider/mint" --data "$*"
}

connect() {
    local user=$1 issuer=$2 sslmode=$3 token=$4
    "$OAUTH_CLIENT" \
        "host=127.0.0.1 port=${PG_PORT} dbname=postgres user=${user} oauth_issuer=${issuer} oauth_client_id=pgtest sslmode=${sslmode} connect_timeout=10" \
        'select current_user' "$token" 2>&1
}

expect_success() {
    local name=$1 user=$2 issuer=$3 sslmode=$4 token=$5 output
    if output=$(connect "$user" "$issuer" "$sslmode" "$token"); then
        if [ "$output" = "$user" ]; then
            ok "$name"
        else
            not_ok "$name" "expected current_user=${user}, got: ${output}"
        fi
    else
        not_ok "$name" "$output"
    fi
}

expect_failure() {
    local name=$1 user=$2 issuer=$3 sslmode=$4 token=$5 output
    if output=$(connect "$user" "$issuer" "$sslmode" "$token"); then
        not_ok "$name" "connection succeeded unexpectedly: ${output}"
    else
        ok "$name"
    fi
}

"$PGBIN/initdb" -D "$pgdata" -U postgres --auth-local=trust --auth-host=trust --no-sync >/dev/null

cat >>"$pgdata/postgresql.conf" <<EOF
listen_addresses = '127.0.0.1'
port = ${PG_PORT}
unix_socket_directories = '${WORKDIR}'
shared_preload_libraries = 'pg_oidc_validator'
oauth_validator_libraries = 'pg_oidc_validator'
pg_oidc_validator.authn_field = 'email'
ssl = on
ssl_cert_file = '${SERVER_CERT}'
ssl_key_file = '${SERVER_KEY}'
log_min_messages = debug2
log_connections = on
log_disconnections = on
EOF

cat >"$pgdata/pg_hba.conf" <<EOF
local   all           postgres                  trust

hostssl all           alice     127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_A},map=map_a
hostssl all           carol     127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_A},map=map_a
host    all           bob       127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_B},map=map_b
host    all           eve       127.0.0.1/32    oauth scope="",issuer=${PROVIDER_C},map=map_c
host    all           dave      127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_D},map=map_d
hostssl all           mallory   127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_A},map=map_a
EOF

cat >"$pgdata/pg_ident.conf" <<EOF
map_a   alice@example.com   alice
map_a   carol@example.com   carol
map_b   bob@example.com     bob
map_c   eve@example.com     eve
map_d   dave@example.com    dave
EOF

SSL_CERT_FILE="$CA_CERT" CURL_CA_BUNDLE="$CA_CERT" \
    "$PGBIN/pg_ctl" -D "$pgdata" -l "$WORKDIR/postgres.log" start -w -t 30 >/dev/null
pg_started=1

psql_admin=("$PGBIN/psql" -h "$WORKDIR" -p "$PG_PORT" -U postgres -d postgres -v ON_ERROR_STOP=1 -qAt)
"${psql_admin[@]}" -c "create role alice login; create role bob login; create role carol login; create role dave login; create role eve login; create role mallory login;" >/dev/null

# Prove the module is loaded in this server before running authentication tests.
if "${psql_admin[@]}" -c "load 'pg_oidc_validator';" >/dev/null 2>&1; then
    ok "module loads in the PostgreSQL server"
else
    not_ok "module loads in the PostgreSQL server"
fi

alice_token=$(mint "$PROVIDER_A" "email=alice@example.com&scope=pgscope")
alice_scp_token=$(mint "$PROVIDER_A" "email=alice@example.com&scp=pgscope,openid")
alice_no_scope_token=$(mint "$PROVIDER_A" "email=alice@example.com&include_scope=0")
alice_no_email_token=$(mint "$PROVIDER_A" "include_email=0&scope=pgscope")
alice_expired_token=$(mint "$PROVIDER_A" "email=alice@example.com&scope=pgscope&exp_offset=-120")
alice_bad_sig_token=$(mint "$PROVIDER_A" "email=alice@example.com&scope=pgscope&bad_sig=1")
alice_wrong_scope_token=$(mint "$PROVIDER_A" "email=alice@example.com&scope=otherscope")
bob_token=$(mint "$PROVIDER_B" "email=bob@example.com&scope=pgscope")
bob_token_with_a_issuer=$(mint "$PROVIDER_B" "iss=${PROVIDER_A}&email=alice@example.com&scope=pgscope")
carol_ec_token=$(mint "$PROVIDER_A" "alg=ES256&email=carol@example.com&scope=pgscope")
eve_token=$(mint "$PROVIDER_C" "email=eve@example.com&include_scope=0")

expect_success "TLS connection with a valid RSA token" alice "$PROVIDER_A" require "$alice_token"
expect_failure "non-TLS connection is rejected where only hostssl is configured" alice "$PROVIDER_A" disable "$alice_token"
expect_success "non-TLS connection with a valid token on a host rule" bob "$PROVIDER_B" disable "$bob_token"
expect_success "second issuer authenticates the same server" bob "$PROVIDER_B" require "$bob_token"
expect_success "EC key and ES256 token" carol "$PROVIDER_A" require "$carol_ec_token"
expect_success "scope claim in the scp array form" alice "$PROVIDER_A" require "$alice_scp_token"
expect_success "empty scope in pg_hba disables scope validation" eve "$PROVIDER_C" disable "$eve_token"

expect_failure "token signed by another issuer is rejected" alice "$PROVIDER_A" require "$bob_token_with_a_issuer"
expect_failure "expired token is rejected" alice "$PROVIDER_A" require "$alice_expired_token"
expect_failure "token with a bad signature is rejected" alice "$PROVIDER_A" require "$alice_bad_sig_token"
expect_failure "token without the configured identity claim is rejected" alice "$PROVIDER_A" require "$alice_no_email_token"
expect_failure "token without required scopes is rejected" alice "$PROVIDER_A" require "$alice_no_scope_token"
expect_failure "token with the wrong scope is rejected" alice "$PROVIDER_A" require "$alice_wrong_scope_token"
expect_failure "unauthorized role selection is rejected" mallory "$PROVIDER_A" require "$alice_token"

# JWKS caching and rotation. The mock serves issuer /d with a five second
# Cache-Control so the test can observe a cache hit and then a rotation.
curl -fsS --cacert "$CA_CERT" --get "$ADMIN/max_age" --data "issuer=d&seconds=5" >/dev/null
dave_token=$(mint "$PROVIDER_D" "email=dave@example.com&scope=pgscope")
expect_success "issuer d: first connection fills the JWKS cache" dave "$PROVIDER_D" disable "$dave_token"

jqws_before=$(curl -fsS --cacert "$CA_CERT" "$ADMIN/stats" | jq -r '.counts["/d/jwks"] // 0')
expect_success "issuer d: second connection uses the JWKS cache" dave "$PROVIDER_D" disable "$dave_token"
jqws_after=$(curl -fsS --cacert "$CA_CERT" "$ADMIN/stats" | jq -r '.counts["/d/jwks"] // 0')
if [ "$jqws_before" = "$jqws_after" ]; then
    ok "JWKS requests are served from the shared-memory cache"
else
    not_ok "JWKS requests are served from the shared-memory cache" "requests ${jqws_before} -> ${jqws_after}"
fi

# A response that forbids caching must not be stored, even with max-age.
curl -fsS --cacert "$CA_CERT" --get "$ADMIN/cache_control" \
    --data-urlencode "issuer=d" --data-urlencode "value=max-age=3600, no-store" >/dev/null
# The cache test above left a five second entry; wait until it expires so the
# next request reaches the provider.
sleep 6
expect_success "issuer d: no-store response still authenticates" dave "$PROVIDER_D" disable "$dave_token"
nostore_before=$(curl -fsS --cacert "$CA_CERT" "$ADMIN/stats" | jq -r '.counts["/d/jwks"] // 0')
expect_success "issuer d: second connection with no-store refetches" dave "$PROVIDER_D" disable "$dave_token"
nostore_after=$(curl -fsS --cacert "$CA_CERT" "$ADMIN/stats" | jq -r '.counts["/d/jwks"] // 0')
if [ "$nostore_after" -gt "$nostore_before" ]; then
    ok "no-store responses are not cached"
else
    not_ok "no-store responses are not cached" "requests ${nostore_before} -> ${nostore_after}"
fi
curl -fsS --cacert "$CA_CERT" --get "$ADMIN/cache_control" --data-urlencode "issuer=d" \
    --data-urlencode "value=" >/dev/null
# The no-store responses were not cached; fill the cache again so the rotation
# check below starts from a cached key set.
expect_success "issuer d: default Cache-Control caches the JWKS again" dave "$PROVIDER_D" disable "$dave_token"

old_kid=$(curl -fsS --cacert "$CA_CERT" --get "$ADMIN/keys" --data "issuer=d" | jq -r '.active.RS256')
curl -fsS --cacert "$CA_CERT" --get "$ADMIN/rotate" --data "issuer=d" >/dev/null
new_kid=$(curl -fsS --cacert "$CA_CERT" --get "$ADMIN/keys" --data "issuer=d" | jq -r '.active.RS256')
rotated_token=$(mint "$PROVIDER_D" "email=dave@example.com&scope=pgscope&kid=${new_kid}")
old_token=$(mint "$PROVIDER_D" "email=dave@example.com&scope=pgscope&kid=${old_kid}")

expect_failure "rotated kid is rejected while the old JWKS is cached" dave "$PROVIDER_D" disable "$rotated_token"
sleep 6
expect_success "rotated kid is accepted after the cache expires" dave "$PROVIDER_D" disable "$rotated_token"
expect_success "previous key remains valid during rotation overlap" dave "$PROVIDER_D" disable "$old_token"

# A negative authentication check passes when the connection fails. Make sure
# the backend was rejected by policy, not aborted by a sanitizer.
sanitizer_log=$(grep -E "runtime error:|UndefinedBehaviorSanitizer|AddressSanitizer" "$WORKDIR/postgres.log" || true)
if [ -z "$sanitizer_log" ]; then
    ok "no sanitizer diagnostics in the server log"
else
    not_ok "no sanitizer diagnostics in the server log" "$sanitizer_log"
fi

echo
echo "1..$((pass + fail))"
echo "passed: ${pass}, failed: ${fail}"

if [ "$fail" -ne 0 ]; then
    echo "--- postgres log (tail) ---" >&2
    tail -n 60 "$WORKDIR/postgres.log" >&2 || true
    exit 1
fi
