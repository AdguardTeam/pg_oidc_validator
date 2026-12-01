#!/usr/bin/env bash
# End-to-end test of the extension image through the CloudNativePG
# spec.postgresql.extensions mechanism.
#
# The cluster uses the unmodified CloudNativePG PostgreSQL image. The
# extension image is mounted by Kubernetes as an ImageVolume at
# /extensions/oidc-validator, and PostgreSQL loads the validator from there.
# The OAuth flow uses a mock OIDC provider inside the cluster and synthetic
# JWTs.
#
# Requirements: docker, kind (v0.33 or newer), kubectl, base64, jq.
#
# Usage:
#   run.sh --artifact <tar.gz> --version <ver> [--extension-image <ref>]
#       [--cnpg-image <ref>] [--cnpg-version <ver>] [--cluster <name>] [--keep]
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)

artifact=""
oauth_client=""
version=""
extension_image="pg-oidc-extension:e2e"
cnpg_image=""
cnpg_version=""
cluster=pg-oidc-e2e
namespace=default
keep=0

while [ $# -gt 0 ]; do
    case "$1" in
    --artifact) artifact=${2:?}; shift 2 ;;
    --oauth-client) oauth_client=${2:?}; shift 2 ;;
    --version) version=${2:?}; shift 2 ;;
    --extension-image) extension_image=${2:?}; shift 2 ;;
    --cnpg-image) cnpg_image=${2:?}; shift 2 ;;
    --cnpg-version) cnpg_version=${2:?}; shift 2 ;;
    --cluster) cluster=${2:?}; shift 2 ;;
    --keep) keep=1; shift ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

: "${artifact:?--artifact is required}"
: "${version:?--version is required}"
test -f "$artifact"
artifact=$(cd "$(dirname "$artifact")" && pwd)/$(basename "$artifact")
oauth_client=${oauth_client:-$root/oauth_conn_test}
test -f "$oauth_client" || {
    echo "--oauth-client must point to the oauth_conn_test helper" >&2
    exit 2
}

for tool in docker kind kubectl jq base64; do
    command -v "$tool" >/dev/null || {
        echo "${tool} is required" >&2
        exit 2
    }
done

# shellcheck disable=SC1091
source "$root/ci/cnpg-test.env"
cnpg_version=${cnpg_version:-$CNPG_OPERATOR_VERSION}
cnpg_image=${cnpg_image:-$(bash "$root/ci/cnpg-image.sh" standard-bookworm image)}

issuer="https://oidc.test/a"
discovery_url="http://mock-oidc.${namespace}.svc.cluster.local:8080/a"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

pass=0
fail=0
fail() {
    echo "test failed: $*" >&2
    exit 1
}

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

binary_sha=$(tar -xOzf "$artifact" lib/pg_oidc_validator.so | sha256sum | cut -d' ' -f1)

cleanup() {
    if [ "$keep" = 0 ]; then
        kind delete cluster --name "$cluster" >/dev/null 2>&1 || true
        docker rmi -f pg-oidc-mock:e2e >/dev/null 2>&1 || true
    fi
}
trap 'cleanup; rm -rf "$work"' EXIT

echo "# build the mock OIDC provider image"
docker build --quiet -t pg-oidc-mock:e2e \
    -f "$root/test/k8s/mock-oidc.Dockerfile" "$root/test/integration" >/dev/null

echo "# create the Kubernetes cluster (Kubernetes 1.35, ImageVolume enabled)"
kind delete cluster --name "$cluster" >/dev/null 2>&1 || true
sed -e "s|__KIND_NODE_IMAGE__|${KIND_NODE_IMAGE}|" \
    "$root/test/k8s/kind-config.yaml" >"$work/kind-config.yaml"
kind create cluster --name "$cluster" --config "$work/kind-config.yaml" --wait 180s

echo "# load the images into the node"
kind load docker-image --name "$cluster" "$extension_image" >/dev/null
kind load docker-image --name "$cluster" pg-oidc-mock:e2e >/dev/null

echo "# install CloudNativePG ${cnpg_version}"
cnpg_minor=${cnpg_version%.*}
kubectl apply --server-side -f \
    "https://raw.githubusercontent.com/cloudnative-pg/cloudnative-pg/release-${cnpg_minor}/releases/cnpg-${cnpg_version}.yaml" \
    >/dev/null
kubectl -n cnpg-system rollout status deploy/cnpg-controller-manager --timeout=300s >/dev/null

echo "# start the in-cluster OIDC provider"
kubectl apply -f "$root/test/k8s/mock-oidc.yaml" >/dev/null
kubectl wait --for=condition=available deploy/mock-oidc --timeout=180s >/dev/null

echo "# create the CloudNativePG cluster with the extension image"
sed -e "s|__CNPG_IMAGE__|${cnpg_image}|" \
    -e "s|__EXTENSION_IMAGE__|${extension_image}|" \
    -e "s|__ISSUER__|${issuer}|" \
    -e "s|__DISCOVERY_URL__|${discovery_url}|" \
    "$root/test/k8s/cluster.yaml" >"$work/cluster.yaml"
kubectl apply -f "$work/cluster.yaml" >/dev/null

echo "# wait for the cluster"
phase=""
for _ in $(seq 1 90); do
    phase=$(kubectl get cluster pg-oidc -n "$namespace" -o jsonpath='{.status.phase}' 2>/dev/null || true)
    if [ "$phase" = "Cluster in healthy state" ]; then
        break
    fi
    sleep 5
done
if [ "$phase" != "Cluster in healthy state" ]; then
    kubectl describe cluster pg-oidc -n "$namespace" >&2 || true
    kubectl get pods -n "$namespace" >&2 || true
    echo "the cluster did not become healthy: ${phase}" >&2
    exit 1
fi
pod=$(kubectl get cluster pg-oidc -n "$namespace" -o jsonpath='{.status.currentPrimary}')
ok "the CloudNativePG cluster is healthy with the extension image"
echo "# primary: ${pod}"

in_pod() {
    kubectl exec -i -n "$namespace" -c postgres "$pod" -- "$@"
}

encode() {
    if base64 --help 2>&1 | grep -q -- "-w"; then
        base64 -w0 "$1"
    else
        base64 -i "$1"
    fi
}

scratch=/dev/shm
if ! in_pod sh -c 'printf "#!/bin/sh\nexit 0\n" > /dev/shm/.exec-probe &&
    chmod 0755 /dev/shm/.exec-probe && /dev/shm/.exec-probe' >/dev/null 2>&1; then
    scratch=/var/lib/postgresql/data
    in_pod sh -c 'printf "#!/bin/sh\nexit 0\n" > /var/lib/postgresql/data/.exec-probe &&
        chmod 0755 /var/lib/postgresql/data/.exec-probe && /var/lib/postgresql/data/.exec-probe' >/dev/null ||
        fail "no executable writable directory in the pod"
fi

mounted=$(in_pod sh -c 'sha256sum /extensions/oidc-validator/lib/pg_oidc_validator.so' 2>&1 | cut -d' ' -f1)
if [ "$mounted" = "$binary_sha" ]; then
    ok "the mounted module is byte-identical to the release archive"
else
    not_ok "the mounted module is byte-identical to the release archive" "image ${mounted}, archive ${binary_sha}"
fi

if in_pod sh -c 'ls /usr/lib/postgresql/18/lib/pg_oidc_validator.so' >/dev/null 2>&1; then
    not_ok "the module is not installed in the PostgreSQL library directory"
else
    ok "the module is not installed in the PostgreSQL library directory"
fi

write_error=$(in_pod sh -c 'touch /extensions/oidc-validator/.write-test' 2>&1 || true)
case "$write_error" in
*"Read-only file system"*) ok "the image volume is mounted read-only" ;;
*) not_ok "the image volume is mounted read-only" "$write_error" ;;
esac

library_path=$(in_pod psql -U postgres -d app -Atc 'show dynamic_library_path' 2>&1)
case "$library_path" in
*"/extensions/oidc-validator/lib"*) ok "dynamic_library_path contains the mounted library directory" ;;
*) not_ok "dynamic_library_path contains the mounted library directory" "$library_path" ;;
esac

control_path=$(in_pod psql -U postgres -d app -Atc 'show extension_control_path' 2>&1)
if [ "$control_path" = '$system' ]; then
    ok "extension_control_path is unchanged for a module without control files"
else
    not_ok "extension_control_path is unchanged for a module without control files" "$control_path"
fi

libraries=$(in_pod psql -U postgres -d app -Atc 'show oauth_validator_libraries' 2>&1)
if [ "$libraries" = "pg_oidc_validator" ]; then
    ok "oauth_validator_libraries names the module"
else
    not_ok "oauth_validator_libraries names the module" "$libraries"
fi

encode "$oauth_client" |
    in_pod sh -c "base64 -d > ${scratch}/oauth_conn_test && chmod 0755 ${scratch}/oauth_conn_test"

mint() {
    kubectl exec -n "$namespace" deploy/mock-oidc -- \
        python3 -c 'import sys, urllib.request; print(urllib.request.urlopen("http://127.0.0.1:8080/a/mint?" + sys.argv[1]).read().decode())' \
        "$1" | tr -d '\n'
}

connect() {
    local user=$1 sslmode=$2 token=$3
    in_pod "${scratch}/oauth_conn_test" \
        "host=127.0.0.1 port=5432 dbname=app user=${user} oauth_issuer=${issuer} oauth_client_id=pgtest sslmode=${sslmode} connect_timeout=10" \
        'select current_user' "$token" 2>&1
}

alice=$(mint "email=alice@example.com&scope=pgscope&iss=https%3A%2F%2Foidc.test%2Fa")
carol=$(mint "email=carol@example.com&scope=pgscope&iss=https%3A%2F%2Foidc.test%2Fa&alg=ES256")

output=$(connect alice disable "$alice" || true)
if [ "$output" = "alice" ]; then
    ok "OAuth authentication without PostgreSQL TLS"
else
    not_ok "OAuth authentication without PostgreSQL TLS" "$output"
fi

output=$(connect alice require "$alice" || true)
if [ "$output" = "alice" ]; then
    ok "OAuth authentication with PostgreSQL TLS"
else
    not_ok "OAuth authentication with PostgreSQL TLS" "$output"
fi

output=$(connect carol require "$carol" || true)
if [ "$output" = "carol" ]; then
    ok "native identity mapping from the email claim"
else
    not_ok "native identity mapping from the email claim" "$output"
fi

if connect mallory require "$alice" >/dev/null 2>&1; then
    not_ok "unauthorized role selection is rejected"
else
    ok "unauthorized role selection is rejected"
fi

echo
echo "1..$((pass + fail))"
echo "passed: ${pass}, failed: ${fail}"

if [ "$fail" -ne 0 ]; then
    echo "--- pod events ---" >&2
    kubectl get events -n "$namespace" --sort-by=.lastTimestamp | tail -20 >&2 || true
    exit 1
fi
