#!/usr/bin/env bash
# Validate the OCI extension image against the unmodified CloudNativePG
# PostgreSQL image.
#
# The extension image filesystem is extracted and mounted read-only at
# /extensions/<name>, which is the layout that Kubernetes ImageVolume provides.
# The PostgreSQL image stays untouched, apart from a test-only CA that is
# bind-mounted over its system trust bundle so that the validator can trust
# the mock OIDC provider.
#
# Usage:
#   run-extension-image.sh --image <ref> --cnpg-image <ref> --work <dir>
#       --version <ver> --artifact <tar.gz> --arch <amd64|arm64>
set -euo pipefail

image=""
cnpg_image=""
work=""
version=""
artifact=""
arch=""
extension_name="oidc-validator"
platform=""

while [ $# -gt 0 ]; do
    case "$1" in
    --image) image=${2:?}; shift 2 ;;
    --cnpg-image) cnpg_image=${2:?}; shift 2 ;;
    --work) work=${2:?}; shift 2 ;;
    --version) version=${2:?}; shift 2 ;;
    --artifact) artifact=${2:?}; shift 2 ;;
    --arch) arch=${2:?}; shift 2 ;;
    --extension-name) extension_name=${2:?}; shift 2 ;;
    --platform) platform=${2:?}; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

for value in image cnpg_image work version artifact arch; do
    if [ -z "${!value}" ]; then
        echo "missing required argument: ${value}" >&2
        exit 2
    fi
done

case "$arch" in
amd64) default_platform=linux/amd64 ;;
arm64) default_platform=linux/arm64 ;;
*)
    echo "unsupported architecture: ${arch}" >&2
    exit 2
    ;;
esac
platform=${platform:-$default_platform}

test -f "$artifact"
mkdir -p "$work"
work=$(cd "$work" && pwd)

fail() {
    echo "extension image validation failed: $*" >&2
    exit 1
}

artifact_sha=$(sha256sum "$artifact" | cut -d' ' -f1)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
tar -xzf "$artifact" -C "$tmp" lib/pg_oidc_validator.so
expected_binary_sha=$(sha256sum "$tmp/lib/pg_oidc_validator.so" | cut -d' ' -f1)

metadata=$(docker image inspect "$image" --format '{{.Os}}/{{.Architecture}}|{{.Config.User}}|{{json .Config.Entrypoint}}|{{json .Config.Cmd}}')
image_platform=$(printf '%s' "$metadata" | cut -d'|' -f1)
image_user=$(printf '%s' "$metadata" | cut -d'|' -f2)
image_entrypoint=$(printf '%s' "$metadata" | cut -d'|' -f3)
image_cmd=$(printf '%s' "$metadata" | cut -d'|' -f4)

[ "$image_platform" = "$platform" ] || fail "image platform is ${image_platform}, expected ${platform}"
[ "$image_entrypoint" = "null" ] || fail "image must not define an entrypoint: ${image_entrypoint}"
[ "$image_cmd" = "null" ] || fail "image must not define a command: ${image_cmd}"
[ "$image_user" = "65532:65532" ] || fail "image user is ${image_user}, expected 65532:65532"

labels=$(docker image inspect "$image" --format '{{json .Config.Labels}}')
jq -e \
    --arg version "$version" \
    '
    .["org.opencontainers.image.version"] == $version and
    (.["org.opencontainers.image.revision"] | test("^[0-9a-f]{40}$")) and
    .["org.opencontainers.image.source"] != null and
    .["io.cloudnativepg.image.base.pgmajor"] == "18" and
    .["io.cloudnativepg.image.base.os"] != null and
    .["io.cloudnativepg.image.base.name"] != null
    ' <<<"$labels" >/dev/null || fail "image labels are incomplete: ${labels}"

echo "image:   ${image} (${image_platform})"
echo "binary:  ${expected_binary_sha}"
echo "archive: ${artifact_sha}"

# Extract the image filesystem. A read-only bind mount of this directory is
# what the test uses, so the image itself is not modified.
extract="$work/extension-rootfs"
rm -rf "$extract" "$work/image-layout"
mkdir -p "$extract" "$work/image-layout"
docker save -o "$work/image.tar" "$image"
tar -xf "$work/image.tar" -C "$work/image-layout"
while IFS= read -r layer; do
    tar -xf "$work/image-layout/$layer" -C "$extract"
done < <(jq -r '.[0].Layers[]' "$work/image-layout/manifest.json")
if find "$extract" -name '.wh.*' | grep -q .; then
    fail "the image layer contains whiteout entries; the test cannot flatten it"
fi

top_level=$(find "$extract" -mindepth 1 -maxdepth 1 | sed 's|^.*/||' | sort)
for entry in $top_level; do
    case "$entry" in
    lib | system | licenses | LICENSE | BUILD-INFO.json) ;;
    *) fail "unexpected entry in the image filesystem: ${entry}" ;;
    esac
done
[ -f "$extract/lib/pg_oidc_validator.so" ] || fail "lib/pg_oidc_validator.so is missing"
[ -f "$extract/LICENSE" ] || fail "LICENSE is missing"
[ -f "$extract/BUILD-INFO.json" ] || fail "BUILD-INFO.json is missing"
if find "$extract" -mindepth 1 -type f -perm /111 2>/dev/null | grep -q . ||
    find "$extract" -mindepth 1 -type f -perm +111 2>/dev/null | grep -q .; then
    fail "the image filesystem must not contain executable files"
fi

image_sha=$(sha256sum "$extract/lib/pg_oidc_validator.so" | cut -d' ' -f1)
[ "$image_sha" = "$expected_binary_sha" ] ||
    fail "binary in the image (${image_sha}) and in the release archive (${expected_binary_sha}) differ"

# trust the throwaway mock provider CA without changing the PostgreSQL image
[ -f "$work/certs/ca.crt" ] || fail "missing ${work}/certs/ca.crt from test/integration"
bundle="$work/ca-bundle.crt"
ca_container=$(docker create --platform "$platform" --entrypoint /nonexistent "$cnpg_image")
docker cp "$ca_container:/etc/ssl/certs/ca-certificates.crt" "$bundle" >/dev/null
docker rm -f "$ca_container" >/dev/null
cat "$work/certs/ca.crt" >>"$bundle"

chmod -R a+rX "$work"
chmod 0755 "$work/in-container-extension.sh" "$work/oauth_conn_test"

docker run --rm --network host --platform "$platform" \
    -v "$extract:/extensions/${extension_name}:ro" \
    -v "$work:/test:ro" \
    -v "$bundle:/etc/ssl/certs/ca-certificates.crt:ro" \
    -e EXTENSION_NAME="$extension_name" \
    -e VALIDATOR_VERSION="$version" \
    -e EXPECTED_BINARY_SHA256="$expected_binary_sha" \
    -e TOKENS_FILE=/test/tokens.env \
    -e OAUTH_CLIENT=/test/oauth_conn_test \
    --entrypoint /test/in-container-extension.sh \
    "$cnpg_image"
