#!/usr/bin/env bash
# shellcheck disable=SC2154
# Gate a packaged release archive before it is published.
#
# Usage:
#   ci/verify-artifact.sh --artifact <tar.gz> --version <ver> --pg-major <n> \
#       --arch <amd64|arm64> [--sums <SHA256SUMS>]
#
# Set LDD_CHECK=1 to also resolve every dynamic symbol. Use that mode inside
# the target CloudNativePG image, where the runtime libraries are installed.
set -euo pipefail

# Values below are assigned by eval of the output of ci/elf-info.sh.
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
artifact=""
version=""
pg_major=""
expected_arch=""
sums=""

while [ $# -gt 0 ]; do
    case "$1" in
    --artifact) artifact=${2:?}; shift 2 ;;
    --version) version=${2:?}; shift 2 ;;
    --pg-major) pg_major=${2:?}; shift 2 ;;
    --arch) expected_arch=${2:?}; shift 2 ;;
    --sums) sums=${2:?}; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

for value in artifact version pg_major expected_arch; do
    if [ -z "${!value}" ]; then
        echo "missing required argument: ${value}" >&2
        exit 2
    fi
done

test -f "$artifact"
artifact_name=$(basename "$artifact")

expected_name="pg_oidc_validator-v${version}-pg${pg_major}-linux-${expected_arch}.tar.gz"
if [ "$artifact_name" != "$expected_name" ]; then
    echo "artifact name ${artifact_name}, expected ${expected_name}" >&2
    exit 1
fi

if [ -n "$sums" ]; then
    sums=$(cd "$(dirname "$sums")" && pwd)/$(basename "$sums")
    (
        cd "$(dirname "$artifact")"
        grep -E " [*]?${artifact_name}\$" "$sums" >/dev/null
        grep -E " [*]?${artifact_name}\$" "$sums" | sha256sum -c -
    )
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
tar -xzf "$artifact" -C "$tmp"

expected_entries=$'BUILD-INFO.json\nLICENSE\nREADME.md\nlib\nlib/pg_oidc_validator.so'
actual_entries=$(tar -tzf "$artifact" | sed 's:/$::' | sort)
if [ "$actual_entries" != "$expected_entries" ]; then
    echo "unexpected archive contents:" >&2
    printf '%s\n' "$actual_entries" >&2
    exit 1
fi

test -f "$tmp/lib/pg_oidc_validator.so"
test -s "$tmp/LICENSE"
test -s "$tmp/README.md"

eval "$("$root/ci/elf-info.sh" "$tmp/lib/pg_oidc_validator.so")"

fail() {
    echo "verification failed: $*" >&2
    exit 1
}

[ "$arch" = "$expected_arch" ] || fail "architecture ${arch}, expected ${expected_arch}"
[ -z "${path_flags:-}" ] || fail "library contains an RPATH/RUNPATH: ${path_flags}"
[ -z "${cxx_runtime:-}" ] || fail "library requires dynamic C++ runtime versions: ${cxx_runtime}"
[ "${curl_abi:-}" = "CURL_OPENSSL_4" ] || fail "libcurl ABI is ${curl_abi:-none}, expected CURL_OPENSSL_4"
case ",${needed}," in
*,libstdc++.so.6,*) fail "library links libstdc++.so.6 dynamically" ;;
esac
glibc_max=$(printf '%s\n' "$glibc_min" | grep -E '^[0-9]+\.[0-9]+$' || true)
[ -n "$glibc_max" ] || fail "could not determine the glibc symbol floor"
awk -v have="$glibc_max" -v limit="2.41" 'BEGIN { exit !(have <= limit) }' ||
    fail "library requires glibc ${glibc_max}, target ABI is glibc 2.41"
[ "$size_bytes" -lt $((2 * 1024 * 1024)) ] || fail "library is ${size_bytes} bytes, limit is 2 MiB"

for symbol in Pg_magic_func _PG_init _PG_oauth_validator_module_init; do
    nm -D --defined-only "$tmp/lib/pg_oidc_validator.so" | grep -E " ${symbol}\$" >/dev/null ||
        fail "missing exported symbol ${symbol}"
done

unexpected_symbols=$(
    nm -D --defined-only "$tmp/lib/pg_oidc_validator.so" |
        awk '$2 ~ /^[TW]$/ { print $3 }' |
        grep -vE '^(Pg_magic_func|_PG_init|_PG_oauth_validator_module_init)$' || true
)
[ -z "$unexpected_symbols" ] || fail "library exports unexpected symbols: ${unexpected_symbols}"

jq -e \
    --arg version "$version" \
    --argjson pg_major "$pg_major" \
    --arg arch "$expected_arch" \
    --arg artifact_name "$expected_name" \
    '
    .schema_version == 1 and
    .module == "pg_oidc_validator" and
    .version == $version and
    .postgres.major == $pg_major and
    .build.architecture == $arch and
    (.source.commit | test("^[0-9a-f]{40}$")) and
    (.source.upstream_base_revision | test("^[0-9a-f]{40}$")) and
    (.runtime.required_packages.debian | index("libcurl4") != null) and
    .artifact.name == $artifact_name
    ' "$tmp/BUILD-INFO.json" >/dev/null || fail "BUILD-INFO.json is incomplete or inconsistent"

if [ "${LDD_CHECK:-0}" = "1" ]; then
    if ! ldd -r "$tmp/lib/pg_oidc_validator.so" >"$tmp/ldd.txt" 2>&1; then
        cat "$tmp/ldd.txt" >&2
        fail "ldd could not resolve the library"
    fi
    # Undefined PostgreSQL symbols are resolved by the server executable at
    # load time. Only a missing shared library is a packaging defect.
    if grep -E 'not found' "$tmp/ldd.txt" >/dev/null; then
        cat "$tmp/ldd.txt" >&2
        fail "missing runtime shared library"
    fi
fi

echo "verified ${artifact_name}"
echo "  architecture: ${arch}"
echo "  glibc:        >= ${glibc_max}"
echo "  needed:       ${needed}"
echo "  size:         ${size_bytes} bytes"
