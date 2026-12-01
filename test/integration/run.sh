#!/usr/bin/env bash
#
# End-to-end integration test for pg_oidc_validator against a real PostgreSQL 18.
#
# It starts a local PostgreSQL instance (no TLS required for the database
# connection) and a local HTTPS OIDC provider that plays several independent
# Kubernetes clusters. Bearer tokens are pre-issued and injected through libpq's
# PQAUTHDATA_OAUTH_BEARER_TOKEN hook (src/oauth_conn_test.cpp), the same hook a
# PgBouncer implementation can use.
#
# Usage: test/integration/run.sh [--skip-build] [--keep]
#
# Environment:
#   PGBIN        PostgreSQL 18 bin directory (default: pg_config --bindir)
#   SUDO         command prefix for installing the module (default: empty)
#   PGPORT       port for the test cluster (default: a free port)
#   WORKDIR      scratch directory (default: mktemp -d)
#   KEEP_WORKDIR keep the scratch directory on success

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

SKIP_BUILD="${SKIP_BUILD:-0}"
KEEP="${KEEP:-0}"

for arg in "$@"; do
  case "$arg" in
    --skip-build) SKIP_BUILD=1 ;;
    --keep) KEEP=1 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

PGBIN="${PGBIN:-$("${PG_CONFIG:-pg_config}" --bindir)}"
SUDO="${SUDO:-}"
WORKDIR="${WORKDIR:-$(mktemp -d "${TMPDIR:-/tmp}/pg-oidc-it.XXXXXX")}"
export PATH="${PGBIN}:${PATH}"

log() { printf '\n=== %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }

if [ "${SKIP_BUILD}" = "0" ]; then
  log "Building pg_oidc_validator"
  make -C "${PROJECT_ROOT}" -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" USE_PGXS=1
  ${SUDO} make -C "${PROJECT_ROOT}" USE_PGXS=1 install
  make -C "${PROJECT_ROOT}" USE_PGXS=1 oauth_conn_test
fi

if [ "$(id -u)" = 0 ] && [ "${PG_OIDC_IT_AS_POSTGRES:-0}" != "1" ] && id postgres >/dev/null 2>&1; then
  log "Re-running as the postgres user (PostgreSQL refuses to run as root)"
  chown -R postgres "${WORKDIR}"
  chmod 0777 "${WORKDIR}"
  chmod 0755 "${PROJECT_ROOT}" 2>/dev/null || true
  exec su postgres -c "PG_OIDC_IT_AS_POSTGRES=1 WORKDIR='${WORKDIR}' PGBIN='${PGBIN}' SKIP_BUILD=1 KEEP='${KEEP}' '${BASH_SOURCE[0]}'"
fi

CONN_TEST="${PROJECT_ROOT}/oauth_conn_test"
CLIENT="${CONN_TEST}"

if [ ! -x "${CLIENT}" ]; then
  echo "missing ${CLIENT}; run without --skip-build" >&2
  exit 1
fi

PGDATA="${WORKDIR}/pgdata"
PROVIDER_DIR="${WORKDIR}/provider"
CERT_DIR="${WORKDIR}/certs"
KEY_DIR="${WORKDIR}/keys"
PROVIDER_LOG="${WORKDIR}/provider.log"
PG_LOG="${WORKDIR}/postgres.log"
REQUESTS_LOG="${PROVIDER_DIR}/requests.log"

mkdir -p "${PGDATA}" "${PROVIDER_DIR}" "${CERT_DIR}" "${KEY_DIR}"

if [ -z "${PGPORT:-}" ]; then
  PGPORT=$(python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
)
fi

PROVIDER_PORT=$(python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
)

BASE_URL="https://localhost:${PROVIDER_PORT}"
ISSUER_EU="${BASE_URL}/issuers/prod-eu"
ISSUER_US="${BASE_URL}/issuers/prod-us"
ISSUER_DEV="${BASE_URL}/issuers/dev"
ISSUER_DEVB="${BASE_URL}/issuers/dev-b"

CLIENT_ISSUER="${ISSUER_EU}"
client_oauth_params() { printf 'oauth_issuer=%s/.well-known/openid-configuration oauth_client_id=pg-oidc-it' "${CLIENT_ISSUER}"; }
use_prod_issuer() { CLIENT_ISSUER="${ISSUER_EU}"; }
use_dev_issuer() { CLIENT_ISSUER="${ISSUER_DEV}"; }
# A validator bug must fail the test instead of hanging it.
if command -v timeout >/dev/null 2>&1; then
  TIMEOUT="timeout 30"
else
  TIMEOUT=""
fi

PASS=0
FAIL=0
CLEANUP_PROVIDER_PID=""

cleanup() {
  local status=$?
  if [ -n "${CLEANUP_PROVIDER_PID}" ]; then
    kill "${CLEANUP_PROVIDER_PID}" 2>/dev/null || true
  fi
  if [ -d "${PGDATA}" ]; then
    pg_ctl -D "${PGDATA}" -m immediate stop >/dev/null 2>&1 || true
  fi
  if [ "${status}" = "0" ] && [ "${KEEP}" = "0" ]; then
    rm -rf "${WORKDIR}"
  else
    echo "work directory kept: ${WORKDIR}"
  fi
  exit "${status}"
}
trap cleanup EXIT

pass() { PASS=$((PASS + 1)); printf '  PASS  %s\n' "$*"; }
fail() { FAIL=$((FAIL + 1)); printf '  FAIL  %s\n' "$*"; }

# check_allowed NAME ROLE CONNINFO_EXTRA TOKEN SQL [EXPECTED_SUBSTRING]
check_allowed() {
  local name="$1" role="$2" extra="$3" token="$4" sql="$5" expected="${6:-}"

  local output
  if output=$(${TIMEOUT} "${CLIENT}" "host=127.0.0.1 port=${PGPORT} dbname=testdb user=${role} $(client_oauth_params) ${extra}" \
      "${sql}" "${token}" 2>&1); then
    if [ -n "${expected}" ] && ! grep -qF -- "${expected}" <<<"${output}"; then
      fail "${name}: expected '${expected}' in output, got '${output}'"
      return
    fi
    pass "${name}"
  else
    fail "${name}: connection should have succeeded: ${output}"
  fi
}

# check_denied NAME ROLE CONNINFO_EXTRA TOKEN [EXPECTED_LOG_SUBSTRING]
check_denied() {
  local name="$1" role="$2" extra="$3" token="$4" expected_log="${5:-}"

  local log_offset
  log_offset=$(wc -c <"${PG_LOG}" 2>/dev/null || echo 0)

  local output
  if output=$(${TIMEOUT} "${CLIENT}" "host=127.0.0.1 port=${PGPORT} dbname=testdb user=${role} $(client_oauth_params) ${extra}" \
      "SELECT 1" "${token}" 2>&1); then
    fail "${name}: connection should have failed but succeeded"
    return
  fi

  if [ -n "${expected_log}" ]; then
    local new_log
    new_log=$(tail -c "+$((log_offset + 1))" "${PG_LOG}" 2>/dev/null || true)
    if ! grep -qF -- "${expected_log}" <<<"${new_log}"; then
      fail "${name}: server log does not contain '${expected_log}'"
      return
    fi
  fi

  pass "${name}"
}

jwks_request_count() {
  local issuer="$1"
  if [ ! -f "${REQUESTS_LOG}" ]; then
    echo 0
    return
  fi
  grep -c "^${issuer##*/}$" "${REQUESTS_LOG}" 2>/dev/null || true
}

# ---------------------------------------------------------------------------
log "Generating TLS material and signing keys"
# ---------------------------------------------------------------------------
openssl req -x509 -newkey rsa:2048 -nodes -days 2 \
  -keyout "${CERT_DIR}/provider.key" -out "${CERT_DIR}/provider.crt" \
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1

openssl req -x509 -newkey rsa:2048 -nodes -days 2 \
  -keyout "${CERT_DIR}/server.key" -out "${CERT_DIR}/server.crt" \
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1

chmod 0600 "${CERT_DIR}/server.key"

for name in eu us dev devb rotated foreign; do
  python3 "${SCRIPT_DIR}/jwt_tools.py" genkey "${KEY_DIR}/${name}.pem"
done

python3 "${SCRIPT_DIR}/jwt_tools.py" jwks "${PROVIDER_DIR}/prod-eu.json" "${KEY_DIR}/eu.pem=eu-key"
python3 "${SCRIPT_DIR}/jwt_tools.py" jwks "${PROVIDER_DIR}/prod-us.json" "${KEY_DIR}/us.pem=us-key"
python3 "${SCRIPT_DIR}/jwt_tools.py" jwks "${PROVIDER_DIR}/dev.json" "${KEY_DIR}/dev.pem=dev-key"
python3 "${SCRIPT_DIR}/jwt_tools.py" jwks "${PROVIDER_DIR}/dev-b.json" "${KEY_DIR}/devb.pem=devb-key"
: > "${REQUESTS_LOG}"
info "keys and JWKS documents created"

# ---------------------------------------------------------------------------
log "Starting the OIDC provider on ${BASE_URL}"
# ---------------------------------------------------------------------------
python3 "${SCRIPT_DIR}/provider.py" --port "${PROVIDER_PORT}" \
  --cert "${CERT_DIR}/provider.crt" --key "${CERT_DIR}/provider.key" \
  --jwks-dir "${PROVIDER_DIR}" >"${PROVIDER_LOG}" 2>&1 &
CLEANUP_PROVIDER_PID=$!

for _ in $(seq 50); do
  if curl -sS --cacert "${CERT_DIR}/provider.crt" "${BASE_URL}/stats" >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done
info "provider is up"

# ---------------------------------------------------------------------------
log "Initializing PostgreSQL ${PGPORT}"
# ---------------------------------------------------------------------------
initdb -D "${PGDATA}" --no-locale --encoding=UTF8 >/dev/null
cat >>"${PGDATA}/postgresql.conf" <<EOF

# --- pg_oidc_validator integration test ---
port = ${PGPORT}
listen_addresses = '127.0.0.1'
unix_socket_directories = '${WORKDIR}'
oauth_validator_libraries = 'pg_oidc_validator'
pg_oidc_validator.jwks_cache_ttl = 600
pg_oidc_validator.jwks_max_stale = 3600
pg_oidc_validator.jwks_refresh_interval = 1
pg_oidc_validator.http_timeout = 10
pg_oidc_validator.clock_skew = 30
pg_oidc_validator.allow_insecure_http = off
pg_oidc_validator.ca_bundle = '${CERT_DIR}/provider.crt' 
ssl = on
ssl_cert_file = '${CERT_DIR}/server.crt'
ssl_key_file = '${CERT_DIR}/server.key'
log_connections = on
fsync = off
synchronous_commit = off
full_page_writes = off
log_min_messages = info
EOF

pg_ctl -D "${PGDATA}" -l "${PG_LOG}" start >/dev/null

for _ in $(seq 100); do
  if psql -h 127.0.0.1 -p "${PGPORT}" -d postgres -c 'SELECT 1' >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done

psql -h 127.0.0.1 -p "${PGPORT}" -d postgres -v ON_ERROR_STOP=1 >/dev/null <<'SQL'
CREATE ROLE dnsbackend_prod LOGIN;
CREATE ROLE dnsbackend_us LOGIN;
CREATE ROLE dnsbackend_dev LOGIN;
CREATE ROLE scoped_user LOGIN;
CREATE ROLE legacy_prod LOGIN;
CREATE ROLE unmapped_role LOGIN;
CREATE ROLE table_owner LOGIN;

CREATE DATABASE testdb OWNER table_owner;
SQL

psql -h 127.0.0.1 -p "${PGPORT}" -d testdb -v ON_ERROR_STOP=1 >/dev/null <<'SQL'
CREATE TABLE public.payload (id integer PRIMARY KEY, body text);
INSERT INTO public.payload VALUES (1, 'row');
GRANT SELECT ON public.payload TO dnsbackend_prod;
GRANT SELECT, INSERT, UPDATE, DELETE ON public.payload TO dnsbackend_dev;
SQL

# ---------------------------------------------------------------------------
log "Configuring OAuth authentication"
# ---------------------------------------------------------------------------
cat >"${PGDATA}/pg_ident.conf" <<'EOF'
# MAPNAME     SYSTEM-USERNAME                                             DATABASE-USERNAME
workloads     prod-eu:system:serviceaccount:prod:dnsbackend-service       dnsbackend_prod
workloads     prod-us:system:serviceaccount:prod:dnsbackend-service       dnsbackend_us
workloads     dev:system:serviceaccount:dev:dnsbackend-service            dnsbackend_dev
workloads     dev:system:serviceaccount:dev:scoped-sa                    scoped_user
workloads     dev-b:system:serviceaccount:dev:burst-sa                  dnsbackend_dev
workloads     legacy-dev-workload                                       legacy_prod
EOF

cat >"${PGDATA}/pg_hba.conf" <<EOF
# TYPE     DATABASE  USER              ADDRESS       METHOD  OPTIONS
# The issuer option is the exact issuer URL of one configured entry; every issuer
# that shares that entry's profile is trusted by this rule.
host       all       scoped_user       127.0.0.1/32  oauth   issuer=${ISSUER_DEV} scope="database" map=workloads
host       all       dnsbackend_dev    127.0.0.1/32  oauth   issuer=${ISSUER_DEV} scope="" map=workloads
host       all       unmapped_role     127.0.0.1/32  oauth   issuer=${ISSUER_DEV} scope="" map=workloads
host       all       legacy_prod       127.0.0.1/32  oauth   issuer=${ISSUER_DEV} scope="database" map=workloads
hostnossl  all       all               127.0.0.1/32  oauth   issuer=${ISSUER_EU} scope="" map=workloads
hostssl    all       all               127.0.0.1/32  oauth   issuer=${ISSUER_EU} scope="" map=workloads
local      all       all                             trust
EOF

ISSUERS_JSON=$(cat <<EOF
[{"name":"prod-eu","issuer":"${ISSUER_EU}","profile":"workloads","jwks_uri":"${BASE_URL}/issuers/prod-eu/jwks","audiences":["agrd-postgres"],"kubernetes":true},
 {"name":"prod-us","issuer":"${ISSUER_US}","profile":"workloads","jwks_uri":"${BASE_URL}/issuers/prod-us/jwks","audiences":["agrd-postgres"],"kubernetes":true},
 {"name":"dev","issuer":"${ISSUER_DEV}","profile":"dev","audiences":["agrd-postgres"],"kubernetes":true},
 {"name":"dev-b","issuer":"${ISSUER_DEVB}","profile":"dev","jwks_uri":"${BASE_URL}/issuers/dev-b/jwks","audiences":["agrd-postgres"],"kubernetes":true}]
EOF
)

# postgresql.conf values are single-line; serialize the configuration compactly.
ISSUERS_JSON=$(printf '%s' "${ISSUERS_JSON}" | python3 -c 'import json,sys; print(json.dumps(json.load(sys.stdin), separators=(",", ":")))')
escaped_issuers=$(printf '%s' "${ISSUERS_JSON}" | sed "s/'/''/g")
printf "\npg_oidc_validator.issuers = '%s'\n" "${escaped_issuers}" >>"${PGDATA}/postgresql.conf"

pg_ctl -D "${PGDATA}" reload >/dev/null
sleep 0.5

if tail -n 40 "${PG_LOG}" | grep -q "contains errors"; then
  echo "configuration reload failed; see ${PG_LOG}" >&2
  tail -n 10 "${PG_LOG}" >&2
  exit 1
fi

# ---------------------------------------------------------------------------
log "Issuing tokens"
# ---------------------------------------------------------------------------
token_eu=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/eu.pem" --kid eu-key \
  --iss "${ISSUER_EU}" --sub "system:serviceaccount:prod:dnsbackend-service")
token_us=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/us.pem" --kid us-key \
  --iss "${ISSUER_US}" --sub "system:serviceaccount:prod:dnsbackend-service")
token_dev=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/dev.pem" --kid dev-key \
  --iss "${ISSUER_DEV}" --sub "system:serviceaccount:dev:dnsbackend-service" \
  --namespace dev)
token_wrong_aud=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/eu.pem" --kid eu-key \
  --iss "${ISSUER_EU}" --aud "kubernetes-api")
token_expired=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/eu.pem" --kid eu-key \
  --iss "${ISSUER_EU}" --iat-offset=-3600 --exp-offset=-60)
token_foreign_key=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/foreign.pem" --kid eu-key \
  --iss "${ISSUER_EU}")
token_unknown_issuer=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/eu.pem" --kid eu-key \
  --iss "${BASE_URL}/issuers/attacker")
token_unmapped=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/dev.pem" --kid dev-key \
  --iss "${ISSUER_DEV}" --sub "system:serviceaccount:dev:other-sa" --namespace dev \
  --service-account other-sa)
token_unsigned=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/eu.pem" --alg none \
  --iss "${ISSUER_EU}")
token_scoped_sa=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/dev.pem" --kid dev-key \
  --iss "${ISSUER_DEV}" --sub "system:serviceaccount:dev:scoped-sa" --namespace dev \
  --service-account scoped-sa --extra '{"scope":"database"}')
token_no_scope=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/dev.pem" --kid dev-key \
  --iss "${ISSUER_DEV}" --sub "system:serviceaccount:dev:scoped-sa" --namespace dev \
  --service-account scoped-sa)
token_burst=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/devb.pem" --kid devb-key \
  --iss "${ISSUER_DEVB}" --sub "system:serviceaccount:dev:burst-sa" --namespace dev \
  --service-account burst-sa)
token_legacy=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/dev.pem" --kid dev-key \
  --iss "${ISSUER_DEV}" --sub "legacy-dev-workload" --no-kubernetes-claims \
  --extra '{"scope":"database"}')
info "tokens issued"

# ---------------------------------------------------------------------------
log "Non-TLS OAUTHBEARER authentication with multiple issuers"
# ---------------------------------------------------------------------------
check_allowed "prod-eu workload maps to dnsbackend_prod" dnsbackend_prod "sslmode=disable" \
  "${token_eu}" "SELECT current_user, system_user" \
  "prod-eu:system:serviceaccount:prod:dnsbackend-service"

check_allowed "prod-us workload maps to dnsbackend_us" dnsbackend_us "sslmode=disable" \
  "${token_us}" "SELECT current_user, system_user" \
  "prod-us:system:serviceaccount:prod:dnsbackend-service"

use_dev_issuer
check_allowed "dev workload maps to dnsbackend_dev" dnsbackend_dev "sslmode=disable" \
  "${token_dev}" "SELECT current_user, system_user" \
  "dev:system:serviceaccount:dev:dnsbackend-service"
use_prod_issuer

check_allowed "read-only role can read" dnsbackend_prod "sslmode=disable" "${token_eu}" \
  "SELECT body FROM payload WHERE id = 1" "row"

if "${CLIENT}" "host=127.0.0.1 port=${PGPORT} dbname=testdb user=dnsbackend_prod $(client_oauth_params) sslmode=disable" \
    "INSERT INTO payload VALUES (2, 'x') RETURNING id" "${token_eu}" >/dev/null 2>&1; then
  fail "read-only role must not write"
else
  pass "read-only role must not write"
fi

check_allowed "read-write role can write" dnsbackend_dev "sslmode=disable" "${token_dev}" \
  "INSERT INTO payload VALUES (3, 'written') RETURNING body" "written"

# ---------------------------------------------------------------------------
log "Identity mapping and cross-cluster isolation"
# ---------------------------------------------------------------------------
check_denied "prod-us token cannot authenticate as dnsbackend_prod" dnsbackend_prod "sslmode=disable" \
  "${token_us}" "no match in usermap"

check_denied "prod-eu token cannot authenticate as dnsbackend_us" dnsbackend_us "sslmode=disable" \
  "${token_eu}" "no match in usermap"

check_denied "dev token cannot use a prod rule" dnsbackend_prod "sslmode=disable" "${token_dev}" \
  "is not trusted by this authentication rule"

use_dev_issuer
check_denied "prod token cannot use the dev rule" dnsbackend_dev "sslmode=disable" "${token_eu}" \
  "is not trusted by this authentication rule"
use_prod_issuer

use_dev_issuer
check_denied "valid token without a mapping is rejected" unmapped_role "sslmode=disable" \
  "${token_unmapped}" "no match in usermap"
use_prod_issuer

check_denied "wrong audience is rejected" dnsbackend_prod "sslmode=disable" "${token_wrong_aud}" \
  "is not allowed for issuer"

check_denied "expired token is rejected" dnsbackend_prod "sslmode=disable" "${token_expired}" \
  "token has expired"

check_denied "token signed by another cluster's key is rejected" dnsbackend_prod "sslmode=disable" \
  "${token_foreign_key}" "signature verification failed"

check_denied "unknown issuer is rejected" dnsbackend_prod "sslmode=disable" "${token_unknown_issuer}" \
  "is not trusted by this authentication rule"

check_denied "unsigned token is rejected" dnsbackend_prod "sslmode=disable" "${token_unsigned}" \
  "unsupported JWT algorithm"

# ---------------------------------------------------------------------------
log "Scope validation"
# ---------------------------------------------------------------------------
use_dev_issuer
check_allowed "token with the required scope is accepted" scoped_user "sslmode=disable" \
  "${token_scoped_sa}" "SELECT current_user" "scoped_user"

check_denied "token without the required scope is rejected" scoped_user "sslmode=disable" \
  "${token_no_scope}" "scope mismatch"
use_prod_issuer

use_dev_issuer
check_allowed "unscoped rule accepts a token without a scope claim" dnsbackend_dev "sslmode=disable" \
  "${token_dev}" "SELECT 1" "1"
use_prod_issuer

# ---------------------------------------------------------------------------
log "TLS-enabled PostgreSQL connection"
# ---------------------------------------------------------------------------
check_allowed "hostssl rule over TLS" dnsbackend_prod \
  "sslmode=require sslrootcert=${CERT_DIR}/server.crt" "${token_eu}" \
  "SELECT ssl FROM pg_stat_ssl WHERE pid = pg_backend_pid()" "t"

# ---------------------------------------------------------------------------
log "JWKS caching across backend processes"
# ---------------------------------------------------------------------------
before=$(jwks_request_count "${ISSUER_EU}")
for _ in $(seq 5); do
  "${CLIENT}" "host=127.0.0.1 port=${PGPORT} dbname=testdb user=dnsbackend_prod $(client_oauth_params) sslmode=disable" \
    "SELECT 1" "${token_eu}" >/dev/null
done
after=$(jwks_request_count "${ISSUER_EU}")
if [ "${before}" = "${after}" ]; then
  pass "5 more connections caused no JWKS request (${before} -> ${after})"
else
  fail "cached JWKS was fetched again (${before} -> ${after})"
fi

# A cold cache for the *dev* issuer: concurrent connections must not each fetch
# the JWKS, regardless of how many backends start at the same time.
use_dev_issuer
burst_before=$(jwks_request_count "${ISSUER_DEVB}")
client_pids=""
for _ in $(seq 10); do
  "${CLIENT}" "host=127.0.0.1 port=${PGPORT} dbname=testdb user=dnsbackend_dev $(client_oauth_params) sslmode=disable" \
    "SELECT 1" "${token_burst}" >/dev/null &
  client_pids="${client_pids} $!"
done
client_failures=0
for pid in ${client_pids}; do
  wait "${pid}" || client_failures=$((client_failures + 1))
done
use_prod_issuer
burst_after=$(jwks_request_count "${ISSUER_DEVB}")
burst_delta=$((burst_after - burst_before))
if [ "${client_failures}" != "0" ]; then
  fail "concurrent connections failed during a cold cache: ${client_failures}"
elif [ "${burst_delta}" -ge 1 ] && [ "${burst_delta}" -le 2 ]; then
  pass "10 concurrent cold-cache connections caused ${burst_delta} JWKS request(s)"
else
  fail "unexpected JWKS request count for concurrent cold cache: ${burst_delta}"
fi

# ---------------------------------------------------------------------------
log "Signing key rotation without restart"
# ---------------------------------------------------------------------------
python3 "${SCRIPT_DIR}/jwt_tools.py" jwks "${PROVIDER_DIR}/prod-eu.json" "${KEY_DIR}/rotated.pem=rotated-key"
# The refresh throttle allows one JWKS fetch per jwks_refresh_interval; wait for it.
sleep 2
rotated_token=$(python3 "${SCRIPT_DIR}/jwt_tools.py" token --key "${KEY_DIR}/rotated.pem" --kid rotated-key \
  --iss "${ISSUER_EU}" --sub "system:serviceaccount:prod:dnsbackend-service")

eu_before_rotation=$(jwks_request_count "${ISSUER_EU}")
check_allowed "token signed with the rotated key is accepted" dnsbackend_prod "sslmode=disable" \
  "${rotated_token}" "SELECT current_user" "dnsbackend_prod"
eu_after_rotation=$(jwks_request_count "${ISSUER_EU}")
rotation_delta=$((eu_after_rotation - eu_before_rotation))
if [ "${rotation_delta}" = "1" ]; then
  pass "key rotation caused exactly 1 JWKS refresh"
else
  fail "key rotation caused ${rotation_delta} JWKS refreshes (expected 1)"
fi

# ---------------------------------------------------------------------------
log "Authentication latency with a warm cache"
# ---------------------------------------------------------------------------
start=$(python3 -c 'import time; print(time.monotonic())')
for _ in $(seq 20); do
  "${CLIENT}" "host=127.0.0.1 port=${PGPORT} dbname=testdb user=dnsbackend_prod $(client_oauth_params) sslmode=disable" \
    "SELECT 1" "${rotated_token}" >/dev/null
done
end=$(python3 -c 'import time; print(time.monotonic())')
awk -v s="${start}" -v e="${end}" 'BEGIN { printf "  INFO  average authenticated connection: %.1f ms\n", (e-s)*1000/20 }'

# ---------------------------------------------------------------------------
log "Single-issuer compatibility mode"
# ---------------------------------------------------------------------------
# An empty issuer list keeps the historical behavior: discovery from the
# pg_hba.conf issuer, the "sub" claim as the identity, and scope validation.
sed -i "s/^pg_oidc_validator\\.issuers = .*/pg_oidc_validator.issuers = ''/" "${PGDATA}/postgresql.conf"
pg_ctl -D "${PGDATA}" reload >/dev/null
sleep 0.5

use_dev_issuer
check_allowed "single-issuer mode still authenticates a token" legacy_prod "sslmode=disable" \
  "${token_legacy}" "SELECT current_user, system_user" "legacy-dev-workload"
use_prod_issuer

# Restore the multi-issuer configuration for the remaining checks.
python3 - "${PGDATA}/postgresql.conf" "${ISSUERS_JSON}" <<'PYEOF'
import re, sys
path, value = sys.argv[1], sys.argv[2]
text = open(path).read()
text = re.sub(r"^pg_oidc_validator\.issuers = .*$", "pg_oidc_validator.issuers = '" + value + "'", text, flags=re.M)
open(path, "w").write(text)
PYEOF
pg_ctl -D "${PGDATA}" reload >/dev/null
sleep 0.5

# ---------------------------------------------------------------------------
log "Configuration reload"
# ---------------------------------------------------------------------------
python3 "${SCRIPT_DIR}/jwt_tools.py" jwks "${PROVIDER_DIR}/prod-us.json" "${KEY_DIR}/us.pem=us-key"
reduced_json=$(python3 - "${ISSUERS_JSON}" <<'PY'
import json, sys
issuers = [entry for entry in json.loads(sys.argv[1]) if entry["name"] != "prod-us"]
print(json.dumps(issuers, separators=(",", ":")))
PY
)
python3 - "${PGDATA}/postgresql.conf" "${reduced_json}" <<'PY'
import re, sys
path, value = sys.argv[1], sys.argv[2]
text = open(path).read()
text = re.sub(r"^pg_oidc_validator\.issuers = .*$", "pg_oidc_validator.issuers = '" + value + "'",
              text, flags=re.M)
open(path, "w").write(text)
PY
pg_ctl -D "${PGDATA}" reload >/dev/null
sleep 0.5

check_denied "removed issuer is rejected after reload" dnsbackend_us "sslmode=disable" "${token_us}" \
  "is not trusted by this authentication rule"
check_allowed "remaining issuer still works after reload" dnsbackend_prod "sslmode=disable" "${rotated_token}" \
  "SELECT current_user" "dnsbackend_prod"

# Invalid configuration must fail closed and name the offending entry.
python3 - "${PGDATA}/postgresql.conf" <<'PY'
import re, sys
path = sys.argv[1]
text = open(path).read()
text = re.sub(r"^pg_oidc_validator\.issuers = .*$",
              "pg_oidc_validator.issuers = '[{broken'",
              text, flags=re.M)
open(path, "w").write(text)
PY
pg_ctl -D "${PGDATA}" reload >/dev/null
sleep 0.5

check_denied "invalid issuer configuration is rejected" dnsbackend_prod "sslmode=disable" "${token_eu}" \
  "is not valid JSON" || true
if grep -qF "pg_oidc_validator.issuers" "${PG_LOG}"; then
  pass "invalid configuration is reported in the server log"
else
  fail "invalid configuration was not reported in the server log"
fi

# ---------------------------------------------------------------------------
log "Expired cache entries"
# ---------------------------------------------------------------------------
# Restart with a zero lifetime so that every stored entry is already expired.
# The next lookup must delete it and fetch again instead of waiting on the
# partition lock that the lookup holds.
sed -i 's/^pg_oidc_validator\.jwks_cache_ttl = .*/pg_oidc_validator.jwks_cache_ttl = 0/' "${PGDATA}/postgresql.conf"
sed -i 's/^pg_oidc_validator\.jwks_max_stale = .*/pg_oidc_validator.jwks_max_stale = 0/' "${PGDATA}/postgresql.conf"
python3 - "${PGDATA}/postgresql.conf" "${ISSUERS_JSON}" <<'PYEOF'
import re, sys
path, value = sys.argv[1], sys.argv[2]
text = open(path).read()
text = re.sub(r"^pg_oidc_validator\.issuers = .*$", "pg_oidc_validator.issuers = '" + value + "'", text, flags=re.M)
open(path, "w").write(text)
PYEOF
pg_ctl -D "${PGDATA}" -m fast restart -l "${PG_LOG}" >/dev/null

expiry_before=$(jwks_request_count "${ISSUER_US}")
check_allowed "authentication refetches an expired JWKS" dnsbackend_us "sslmode=disable" "${token_us}" \
  "SELECT 1" "1"
sleep 2
check_allowed "authentication after expiry does not hang" dnsbackend_us "sslmode=disable" "${token_us}" \
  "SELECT 1" "1"
expiry_after=$(jwks_request_count "${ISSUER_US}")
expiry_delta=$((expiry_after - expiry_before))
if [ "${expiry_delta}" = "2" ]; then
  pass "two expired lookups caused two JWKS requests"
else
  fail "unexpected JWKS request count after expiry: ${expiry_delta}"
fi

# ---------------------------------------------------------------------------
log "PG18 server error log"
# ---------------------------------------------------------------------------
grep -E "OAuth|oauth" "${PG_LOG}" | tail -n 15 || true

# ---------------------------------------------------------------------------
printf '\n=== Summary\n'
printf '  passed: %s\n  failed: %s\n' "${PASS}" "${FAIL}"
printf '  JWKS requests per issuer:\n'
if [ -f "${REQUESTS_LOG}" ]; then
  for issuer in prod-eu prod-us dev; do
    printf '    %-8s %s\n' "${issuer}" "$(jwks_request_count "${issuer}")"
  done
fi

if [ "${FAIL}" != "0" ]; then
  echo "  server log: ${PG_LOG}"
  exit 1
fi
