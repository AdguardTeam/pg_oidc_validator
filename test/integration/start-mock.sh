#!/usr/bin/env bash
# Start the mock OIDC provider and write the environment file used by run.sh
# and by the CloudNativePG image test.
set -euo pipefail

work=${1:?usage: start-mock.sh <work-directory>}
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
port=${MOCK_PORT:-9443}
bind=${MOCK_BIND:-127.0.0.1}
public_host=${MOCK_PUBLIC_HOST:-127.0.0.1}

mkdir -p "$work"
"$root/test/integration/certs.sh" "$work/certs"

python3 "$root/test/integration/mock_oidc.py" \
    --port "$port" \
    --bind "$bind" \
    --public-host "$public_host" \
    --cert "$work/certs/server.crt" \
    --key "$work/certs/server.key" \
    --max-age 60 >"$work/mock.log" 2>&1 &
mock_pid=$!
echo "$mock_pid" >"$work/mock.pid"

cat >"$work/provider.env" <<EOF
MOCK_PORT=$port
MOCK_PID=$mock_pid
PROVIDER_A=https://${public_host}:${port}/a
PROVIDER_B=https://${public_host}:${port}/b
PROVIDER_C=https://${public_host}:${port}/c
PROVIDER_D=https://${public_host}:${port}/d
ADMIN=https://${public_host}:${port}/admin
CA_CERT=$work/certs/ca.crt
SERVER_CERT=$work/certs/server.crt
SERVER_KEY=$work/certs/server.key
EOF

for _ in $(seq 1 120); do
    if curl -fsS --cacert "$work/certs/ca.crt" \
        "https://${public_host}:${port}/a/.well-known/openid-configuration" >/dev/null 2>&1; then
        exit 0
    fi
    if ! kill -0 "$mock_pid" 2>/dev/null; then
        echo "mock OIDC provider exited during startup" >&2
        cat "$work/mock.log" >&2
        exit 1
    fi
    sleep 0.5
done

echo "mock OIDC provider did not become ready" >&2
cat "$work/mock.log" >&2
exit 1
