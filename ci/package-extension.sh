#!/usr/bin/env bash
# Stage the CloudNativePG extension image filesystem for one architecture.
#
# The validator binary is taken from the validated release archive, so the
# image and the archive ship the same bytes. The runtime libraries are
# resolved inside the build image against the libraries of the target
# PostgreSQL image, and only the missing ones are copied to "system".
#
# Usage:
#   package-extension.sh --artifact <tar.gz> --version <ver> --pg-major <n>
#       --arch <amd64|arm64> --cnpg-image <ref> --builder-image <ref>
#       --distribution <bookworm> --out <dir>
#       [--source-commit <sha>] [--platform <linux/arch>] [--skip-collect-libs]
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

artifact=""
version=""
pg_major=""
arch=""
cnpg_image=""
builder_image=""
distribution="bookworm"
out=""
source_commit=""
platform=""
skip_collect_libs=0

while [ $# -gt 0 ]; do
    case "$1" in
    --artifact) artifact=${2:?}; shift 2 ;;
    --version) version=${2:?}; shift 2 ;;
    --pg-major) pg_major=${2:?}; shift 2 ;;
    --arch) arch=${2:?}; shift 2 ;;
    --cnpg-image) cnpg_image=${2:?}; shift 2 ;;
    --builder-image) builder_image=${2:?}; shift 2 ;;
    --distribution) distribution=${2:?}; shift 2 ;;
    --out) out=${2:?}; shift 2 ;;
    --source-commit) source_commit=${2:?}; shift 2 ;;
    --platform) platform=${2:?}; shift 2 ;;
    --skip-collect-libs) skip_collect_libs=1; shift ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

for value in artifact version pg_major arch cnpg_image builder_image out; do
    if [ -z "${!value}" ]; then
        echo "missing required argument: ${value}" >&2
        exit 2
    fi
done

test -f "$artifact"
artifact=$(cd "$(dirname "$artifact")" && pwd)/$(basename "$artifact")
root=$(cd "$root" && pwd)
mkdir -p "$out"
out=$(cd "$out" && pwd)

case "$arch" in
amd64) default_platform=linux/amd64 ;;
arm64) default_platform=linux/arm64 ;;
*)
    echo "unsupported architecture: ${arch}" >&2
    exit 2
    ;;
esac
platform=${platform:-$default_platform}

if [ -z "$source_commit" ]; then
    source_commit=$(git -C "$root" rev-parse HEAD 2>/dev/null || true)
fi

# The work directory lives next to the output so that a container can mount
# it. Some container runtimes do not share the system temp directory.
work="$out/.package-work"
rm -rf "$work"
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT

artifact_name=$(basename "$artifact")
mkdir -p "$work/artifact"
tar -xzf "$artifact" -C "$work/artifact"
test -f "$work/artifact/lib/pg_oidc_validator.so"
test -f "$work/artifact/BUILD-INFO.json"

artifact_sha256=$(sha256sum "$artifact" | cut -d' ' -f1)
binary_sha256=$(sha256sum "$work/artifact/lib/pg_oidc_validator.so" | cut -d' ' -f1)
binary_size=$(wc -c <"$work/artifact/lib/pg_oidc_validator.so")

rootfs="$out/rootfs-linux-${arch}"
rm -rf "$rootfs"
mkdir -p "$rootfs/lib"
install -m 0644 "$work/artifact/lib/pg_oidc_validator.so" "$rootfs/lib/pg_oidc_validator.so"
install -m 0644 "$work/artifact/LICENSE" "$rootfs/LICENSE"

system_libraries="[]"
if [ "$skip_collect_libs" = 0 ]; then
    echo "collecting the shared libraries missing from ${cnpg_image} (${platform})"
    docker run --rm --platform "$platform" --entrypoint bash "$cnpg_image" -c 'ldconfig -p' \
        >"$work/target-ldconfig.txt"
    awk '$1 ~ /\.so/ { print $1 }' "$work/target-ldconfig.txt" | sort -u >"$work/target-sonames.txt"
    if [ ! -s "$work/target-sonames.txt" ]; then
        echo "target image ${cnpg_image} reported no shared libraries" >&2
        exit 1
    fi

    mkdir -p "$rootfs/system"
    docker run --rm --platform "$platform" \
        --user "$(id -u):$(id -g)" \
        -e HOME=/tmp \
        -v "$root:$root:ro" \
        -v "$work/artifact:/artifact:ro" \
        -v "$out:$out" \
        -v "$work:/work:ro" \
        "$builder_image" \
        "$root/ci/collect-system-libs.sh" \
        --module /artifact/lib/pg_oidc_validator.so \
        --provided /work/target-sonames.txt \
        --dest "$rootfs/system" \
        --report "$out/system-libraries-linux-${arch}.json" \
        --licenses "$rootfs/licenses"
    system_libraries=$(cat "$out/system-libraries-linux-${arch}.json")
else
    echo "skipping the library collection step"
fi

rmdir "$rootfs/system" 2>/dev/null || true

if [ -z "$system_libraries" ] || [ "$system_libraries" = "null" ]; then
    system_libraries="[]"
fi

system_present=0
if [ -d "$rootfs/system" ]; then
    system_present=1
fi

ld_library_path="[]"
if [ "$system_present" = 1 ]; then
    ld_library_path='["system"]'
fi

layout=('LICENSE' 'BUILD-INFO.json' 'lib/pg_oidc_validator.so')
if [ "$system_present" = 1 ]; then
    layout+=('system')
fi
if [ -d "$rootfs/licenses" ]; then
    layout+=('licenses')
fi
layout_json=$(printf '%s\n' "${layout[@]}" | jq -R . | jq -s 'sort')

jq \
    --arg arch "$arch" \
    --argjson pg_major "$pg_major" \
    --arg distribution "$distribution" \
    --arg target_image "$cnpg_image" \
    --arg binary_sha256 "$binary_sha256" \
    --argjson binary_size "$binary_size" \
    --arg artifact_name "$artifact_name" \
    --arg artifact_sha256 "$artifact_sha256" \
    --arg source_commit "$source_commit" \
    --argjson system_libraries "$system_libraries" \
    --argjson ld_library_path "$ld_library_path" \
    --argjson layout "$layout_json" \
    --arg system_present "$system_present" \
    '
    .extension = {
        name: "oidc-validator",
        postgres_major: $pg_major,
        distribution: $distribution,
        architecture: $arch,
        target_image: $target_image,
        ld_library_path: $ld_library_path,
        binary: {
            path: "lib/pg_oidc_validator.so",
            sha256: $binary_sha256,
            size: $binary_size
        },
        artifact: {
            name: $artifact_name,
            sha256: $artifact_sha256
        },
        system_libraries: $system_libraries,
        includes_system_directory: ($system_present == "1"),
        source_commit: $source_commit,
        layout: $layout
    }
    ' "$work/artifact/BUILD-INFO.json" >"$rootfs/BUILD-INFO.json"

find "$rootfs" -type d -exec chmod 0755 {} +
find "$rootfs" -type f -exec chmod 0644 {} +

if tar --sort=name -cf /dev/null /dev/null >/dev/null 2>&1; then
    rootfs_sha256=$(
        tar --sort=name --owner=0 --group=0 --numeric-owner --mtime='@0' \
            -C "$rootfs" -cf - . | sha256sum | cut -d' ' -f1
    )
else
    rootfs_sha256=$(
        tar -C "$rootfs" -cf - . | sha256sum | cut -d' ' -f1
    )
fi
rootfs_size=$(find "$rootfs" -type f -exec wc -c {} + | awk '$2 != "total" { total += $1 } END { print total + 0 }')

mkdir -p "$out"
cat >"$out/metadata-linux-${arch}.env" <<EOF
VERSION=${version}
PG_MAJOR=${pg_major}
ARCH=${arch}
DISTRIBUTION=${distribution}
CNPG_IMAGE=${cnpg_image}
BINARY_SHA256=${binary_sha256}
ARTIFACT_NAME=${artifact_name}
ARTIFACT_SHA256=${artifact_sha256}
ROOTFS_SHA256=${rootfs_sha256}
ROOTFS_SIZE=${rootfs_size}
HAS_SYSTEM_DIR=${system_present}
SYSTEM_LIBRARIES=$(printf '%s' "$system_libraries" | jq -r '[.[].soname] | join(",")')
EOF

echo "staged ${rootfs}"
echo "  binary sha256: ${binary_sha256}"
echo "  rootfs sha256: ${rootfs_sha256}"
echo "  rootfs size:   ${rootfs_size} bytes"
echo "  system libs:   $(printf '%s' "$system_libraries" | jq -r '[.[].soname] | join(",")')"
