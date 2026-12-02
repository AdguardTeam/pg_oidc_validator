#!/usr/bin/env bash
# Authenticate with the validator that is loaded from a mounted extension
# image, inside the unmodified CloudNativePG PostgreSQL image.
#
# This script runs as the non-root "postgres" user of the image. The extension
# image filesystem is mounted read-only at /extensions/<EXTENSION_NAME>; the
# module is not installed in pg_config --pkglibdir.
#
# Required environment:
#   VALIDATOR_VERSION          release version, e.g. 1.1.0-adg.1
#   EXPECTED_BINARY_SHA256     sha256 of lib/pg_oidc_validator.so in the release archive
# Optional:
#   EXTENSION_NAME             default "oidc-validator"
#   TEST_DIR                   default "/test"
#   TOKENS_FILE                default "$TEST_DIR/tokens.env"
#   PG_PORT                    default 55433
#   PGBIN                      default "$(pg_config --bindir)"
#
# /test must contain tokens.env and certs/ from test/cnpg/make-tokens.sh, and
# the oauth_conn_test helper.
set -euo pipefail

EXTENSION_NAME=${EXTENSION_NAME:-oidc-validator}
EXTENSION_DIR=/extensions/$EXTENSION_NAME
TEST_DIR=${TEST_DIR:-/test}
TOKENS_FILE=${TOKENS_FILE:-$TEST_DIR/tokens.env}
PG_PORT=${PG_PORT:-55433}
PGBIN=${PGBIN:-$(pg_config --bindir)}
OAUTH_CLIENT=${OAUTH_CLIENT:-$TEST_DIR/oauth_conn_test}
WORKDIR=${WORKDIR:-/tmp/pg_oidc_validator_extension_test}
PGDATA=$WORKDIR/pgdata

: "${VALIDATOR_VERSION:?VALIDATOR_VERSION is required}"
: "${EXPECTED_BINARY_SHA256:?EXPECTED_BINARY_SHA256 is required}"

# shellcheck disable=SC1090
source "$TOKENS_FILE"

CA_CERT=$TEST_DIR/$CA_CERT
SERVER_CERT=$TEST_DIR/$SERVER_CERT
SERVER_KEY=$TEST_DIR/$SERVER_KEY

rm -rf "$WORKDIR"
mkdir -p "$WORKDIR"
cp "$SERVER_CERT" "$WORKDIR/server.crt"
cp "$SERVER_KEY" "$WORKDIR/server.key"
chmod 600 "$WORKDIR/server.key"

pg_started=0
cleanup() {
    set +e
    if [ "$pg_started" = 1 ]; then
        "$PGBIN/pg_ctl" -D "$PGDATA" stop -m immediate >/dev/null 2>&1
    fi
}
trap cleanup EXIT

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

connect() {
    local user=$1 issuer=$2 sslmode=$3 token=$4
    LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-}" "$OAUTH_CLIENT" \
        "host=127.0.0.1 port=${PG_PORT} dbname=postgres user=${user} oauth_issuer=${issuer} oauth_client_id=pgtest sslmode=${sslmode} connect_timeout=10" \
        'select current_user' "$token" 2>&1
}

expect_success() {
    local name=$1 user=$2 issuer=$3 sslmode=$4 token=$5 output
    if output=$(connect "$user" "$issuer" "$sslmode" "$token"); then
        if [ "$output" = "$user" ]; then ok "$name"; else not_ok "$name" "got: ${output}"; fi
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

# The module must come from the mounted image, not from the server's library
# directory. A test that copies the module into pkglibdir proves nothing about
# ImageVolume support.
if compgen -G "$(pg_config --pkglibdir)/pg_oidc_validator*" >/dev/null; then
    echo "pg_oidc_validator is installed in $(pg_config --pkglibdir); the test must not use it" >&2
    exit 1
fi

if [ ! -f "$EXTENSION_DIR/lib/pg_oidc_validator.so" ]; then
    echo "the extension image is not mounted at ${EXTENSION_DIR}" >&2
    exit 1
fi

if [ ! -r "$EXTENSION_DIR/BUILD-INFO.json" ] || [ ! -r "$EXTENSION_DIR/LICENSE" ]; then
    echo "the extension image is not readable by $(id -u)" >&2
    exit 1
fi

module_sha=$(sha256sum "$EXTENSION_DIR/lib/pg_oidc_validator.so" | cut -d' ' -f1)
if [ "$module_sha" = "$EXPECTED_BINARY_SHA256" ]; then
    ok "the mounted module is byte-identical to the release archive"
else
    not_ok "the mounted module is byte-identical to the release archive" \
        "image ${module_sha}, archive ${EXPECTED_BINARY_SHA256}"
fi

if grep -Fq "\"sha256\": \"$EXPECTED_BINARY_SHA256\"" "$EXTENSION_DIR/BUILD-INFO.json" &&
    grep -Fq "\"version\": \"$VALIDATOR_VERSION\"" "$EXTENSION_DIR/BUILD-INFO.json"; then
    ok "BUILD-INFO.json records the release version and binary checksum"
else
    not_ok "BUILD-INFO.json records the release version and binary checksum" "$(cat "$EXTENSION_DIR/BUILD-INFO.json")"
fi

write_error=$(touch "$EXTENSION_DIR/.write-test" 2>&1 || true)
case "$write_error" in
*"Read-only file system"*)
    ok "the extension volume is mounted read-only"
    ;;
*)
    rm -f "$EXTENSION_DIR/.write-test" 2>/dev/null || true
    not_ok "the extension volume is mounted read-only" "$write_error"
    ;;
esac

if [ -d "$EXTENSION_DIR/share" ]; then
    not_ok "the image has no extension control directory"
else
    ok "the image has no extension control directory"
fi

if [ -d "$EXTENSION_DIR/system" ]; then
    LD_LIBRARY_PATH="$EXTENSION_DIR/system" ldd "$EXTENSION_DIR/lib/pg_oidc_validator.so" \
        >"$WORKDIR/ldd.txt" 2>&1 || true
    if grep -q 'not found' "$WORKDIR/ldd.txt"; then
        cat "$WORKDIR/ldd.txt" >&2
        not_ok "the module finds every runtime library"
    else
        ok "the module finds every runtime library"
    fi
    if grep -q "$EXTENSION_DIR/system" "$WORKDIR/ldd.txt"; then
        ok "the runtime libraries come from the extension image"
    else
        not_ok "the runtime libraries come from the extension image" "$(cat "$WORKDIR/ldd.txt")"
    fi
    LD_LIBRARY_PATH="$EXTENSION_DIR/system"
    export LD_LIBRARY_PATH
else
    ok "the module needs no additional runtime library"
fi

"$PGBIN/initdb" -D "$PGDATA" -U postgres --auth-local=trust --auth-host=trust --no-sync >/dev/null

cat >>"$PGDATA/postgresql.conf" <<EOF
listen_addresses = '127.0.0.1'
port = ${PG_PORT}
unix_socket_directories = '${WORKDIR}'
shared_preload_libraries = 'pg_oidc_validator'
dynamic_library_path = '${EXTENSION_DIR}/lib:\$libdir'
oauth_validator_libraries = 'pg_oidc_validator'
pg_oidc_validator.authn_field = 'email'
ssl = on
ssl_cert_file = '${WORKDIR}/server.crt'
ssl_key_file = '${WORKDIR}/server.key'
log_min_messages = debug2
EOF

cat >"$PGDATA/pg_hba.conf" <<EOF
local   all           postgres                  trust

hostssl all           alice     127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_A},map=map_a
hostssl all           carol     127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_A},map=map_a
host    all           bob       127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_B},map=map_b
host    all           eve       127.0.0.1/32    oauth scope="",issuer=${PROVIDER_C},map=map_c
hostssl all           mallory   127.0.0.1/32    oauth scope="pgscope",issuer=${PROVIDER_A},map=map_a
EOF

cat >"$PGDATA/pg_ident.conf" <<EOF
map_a   alice@example.com   alice
map_a   carol@example.com   carol
map_b   bob@example.com     bob
map_c   eve@example.com     eve
EOF

"$PGBIN/pg_ctl" -D "$PGDATA" -l "$WORKDIR/postgres.log" start -w -t 30 >/dev/null
pg_started=1
ok "PostgreSQL starts with ${VALIDATOR_VERSION} loaded from the extension image"

PSQL=("$PGBIN/psql" -h "$WORKDIR" -p "$PG_PORT" -U postgres -d postgres -v ON_ERROR_STOP=1 -qAt)
"${PSQL[@]}" -c "create role alice login; create role bob login; create role carol login; create role eve login; create role mallory login;" >/dev/null

loaded=$("${PSQL[@]}" -c "select * from pg_get_loaded_modules();" 2>&1 || true)
case "$loaded" in
*"$VALIDATOR_VERSION"*) ok "pg_get_loaded_modules reports ${VALIDATOR_VERSION}" ;;
*) not_ok "pg_get_loaded_modules reports ${VALIDATOR_VERSION}" "$loaded" ;;
esac

dynamic_library_path=$("${PSQL[@]}" -c "show dynamic_library_path;" 2>&1 || true)
case "$dynamic_library_path" in
*"${EXTENSION_DIR}/lib"*) ok "dynamic_library_path points at the mounted image" ;;
*) not_ok "dynamic_library_path points at the mounted image" "$dynamic_library_path" ;;
esac

expect_success "TLS authentication with the mounted module" alice "$PROVIDER_A" require "$TOKEN_ALICE"
expect_success "native role mapping from the email claim" alice "$PROVIDER_A" require "$TOKEN_ALICE"
expect_success "multi-issuer authentication, issuer B" bob "$PROVIDER_B" disable "$TOKEN_BOB"
expect_success "multi-issuer authentication, issuer A with an EC key" carol "$PROVIDER_A" require "$TOKEN_CAROL"
expect_success "non-TLS authentication" bob "$PROVIDER_B" disable "$TOKEN_BOB"
expect_success "empty scope opt-out" eve "$PROVIDER_C" disable "$TOKEN_EVE"
expect_failure "unauthorized role selection is rejected" mallory "$PROVIDER_A" require "$TOKEN_ALICE"
expect_failure "non-TLS connection is rejected where only hostssl is configured" alice "$PROVIDER_A" disable "$TOKEN_ALICE"

echo
echo "1..$((pass + fail))"
echo "passed: ${pass}, failed: ${fail}"

if [ "$fail" -ne 0 ]; then
    echo "--- postgres log (tail) ---" >&2
    tail -n 60 "$WORKDIR/postgres.log" >&2 || true
    exit 1
fi
