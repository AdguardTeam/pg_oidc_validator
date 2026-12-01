#!/usr/bin/env bash
# Generate a throwaway CA and a server certificate for the test OIDC provider
# and for PostgreSQL TLS tests. The certificate is valid for localhost and
# 127.0.0.1 only.
set -euo pipefail

out=${1:?usage: certs.sh <output-directory>}
mkdir -p "$out"
rm -f "$out"/ca.crt "$out"/ca.key "$out"/server.crt "$out"/server.key "$out"/server.csr "$out"/server.ext "$out"/ca.srl

openssl req -x509 -newkey rsa:2048 -sha256 -days 2 -nodes \
    -keyout "$out/ca.key" -out "$out/ca.crt" \
    -subj "/CN=pg_oidc_validator test CA" \
    -addext "basicConstraints=critical,CA:TRUE" \
    -addext "keyUsage=critical,keyCertSign,cRLSign" >/dev/null 2>&1

openssl req -newkey rsa:2048 -nodes \
    -keyout "$out/server.key" -out "$out/server.csr" \
    -subj "/CN=localhost" >/dev/null 2>&1

cat >"$out/server.ext" <<'EOF'
subjectAltName=DNS:localhost,DNS:host.docker.internal,IP:127.0.0.1
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
EOF

openssl x509 -req -in "$out/server.csr" -CA "$out/ca.crt" -CAkey "$out/ca.key" \
    -CAcreateserial -days 2 -sha256 -extfile "$out/server.ext" \
    -out "$out/server.crt" >/dev/null 2>&1

rm -f "$out/server.csr" "$out/server.ext" "$out/ca.srl"
chmod 600 "$out/ca.key" "$out/server.key"
chmod 644 "$out/ca.crt" "$out/server.crt"
