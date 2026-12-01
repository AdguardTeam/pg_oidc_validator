#!/usr/bin/env bash
# shellcheck disable=SC2154
# Build a release-ready archive for one PostgreSQL major version and one CPU
# architecture. Run this script inside ci/builder.Dockerfile.
#
# Required environment:
#   VERSION        downstream version without the leading "v", e.g. 1.1.0-adg.1
#   OUT_DIR        writable output directory
# Optional:
#   PG_MAJOR            default 18
#   PG_CONFIG           default pg_config from PATH
#   TARGET_ARCH         default dpkg --print-architecture
#   SOURCE_COMMIT       default git HEAD
#   SOURCE_DATE_EPOCH   default commit timestamp
#   BUILD_DISTRIBUTION  default debian-12-bookworm
#   BUILD_IMAGE         base image reference, default "unknown"
#   MAX_GLIBC           default 2.36
set -euo pipefail

# Values below are assigned by eval of the output of ci/elf-info.sh.
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

PG_MAJOR=${PG_MAJOR:-18}
VERSION=${VERSION:?VERSION is required}
OUT_DIR=${OUT_DIR:?OUT_DIR is required}
PG_CONFIG=${PG_CONFIG:-$(command -v pg_config)}
TARGET_ARCH=${TARGET_ARCH:-$(dpkg --print-architecture)}
BUILD_DISTRIBUTION=${BUILD_DISTRIBUTION:-debian-12-bookworm}
BUILD_IMAGE=${BUILD_IMAGE:-unknown}
MAX_GLIBC=${MAX_GLIBC:-2.36}

# shellcheck disable=SC1091
source ci/upstream.env

if [ -z "${SOURCE_COMMIT:-}" ]; then
    SOURCE_COMMIT=$(git rev-parse HEAD)
fi
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git show -s --format=%ct HEAD 2>/dev/null || date +%s)
fi

pg_version=$("$PG_CONFIG" --version)
detected_major=$(printf '%s\n' "$pg_version" | sed -E 's/^PostgreSQL ([0-9]+).*/\1/')
if [ "$detected_major" != "$PG_MAJOR" ]; then
    echo "pg_config reports major ${detected_major}, expected ${PG_MAJOR}" >&2
    exit 1
fi

compiler=$(g++ --version | head -1)

mkdir -p "$OUT_DIR"
rm -rf "$OUT_DIR/stage"
mkdir -p "$OUT_DIR/stage/lib"

echo "::group::build pg_oidc_validator ${VERSION} (pg${PG_MAJOR}, linux/${TARGET_ARCH})"
rm -f pg_oidc_validator.so oauth_conn_test src/*.o src/*.bc src/*.so

make USE_PGXS=1 with_llvm=no \
    PG_CONFIG="$PG_CONFIG" \
    PG_OIDC_VALIDATOR_VERSION="$VERSION" \
    -j"$(nproc)"

strip --strip-unneeded pg_oidc_validator.so

make USE_PGXS=1 with_llvm=no \
    PG_CONFIG="$PG_CONFIG" \
    oauth_conn_test
echo "::endgroup::"

install -m 0755 pg_oidc_validator.so "$OUT_DIR/stage/lib/pg_oidc_validator.so"
install -m 0644 LICENSE.txt "$OUT_DIR/stage/LICENSE"
install -m 0644 README.md "$OUT_DIR/stage/README.md"
install -m 0755 oauth_conn_test "$OUT_DIR/oauth_conn_test"

eval "$(ci/elf-info.sh "$OUT_DIR/stage/lib/pg_oidc_validator.so")"

if [ "$arch" != "$TARGET_ARCH" ]; then
    echo "built library architecture ${arch}, expected ${TARGET_ARCH}" >&2
    exit 1
fi
if [ -n "${cxx_runtime:-}" ]; then
    echo "library requires a dynamic C++ runtime (${cxx_runtime})" >&2
    exit 1
fi
if awk -v have="$glibc_min" -v limit="$MAX_GLIBC" 'BEGIN { exit !(have > limit) }'; then
    echo "library requires glibc ${glibc_min}, limit is ${MAX_GLIBC}" >&2
    exit 1
fi

packages=()
IFS=',' read -ra libs <<<"$needed"
for lib in "${libs[@]}"; do
    case "$lib" in
    libc.so.6 | ld-linux-*.so.*) packages+=("libc6") ;;
    libcurl.so.4) packages+=("libcurl4") ;;
    libcrypto.so.3 | libssl.so.3) packages+=("libssl3") ;;
    libm.so.6 | libdl.so.2 | libpthread.so.0 | librt.so.1) packages+=("libc6") ;;
    libgcc_s.so.1) packages+=("libgcc-s1") ;;
    *) echo "unmapped runtime dependency: ${lib}" >&2; exit 1 ;;
    esac
done

required_packages=$(printf '%s\n' "${packages[@]}" | sort -u | jq -R . | jq -s -c .)
needed_json=$(printf '%s\n' "${libs[@]}" | jq -R . | jq -s -c .)

artifact_name="pg_oidc_validator-v${VERSION}-pg${PG_MAJOR}-linux-${TARGET_ARCH}.tar.gz"

jq -n \
    --arg module_name "pg_oidc_validator" \
    --arg version "$VERSION" \
    --arg source_repository "https://github.com/AdguardTeam/pg_oidc_validator" \
    --arg source_commit "$SOURCE_COMMIT" \
    --arg upstream_repository "$UPSTREAM_REPOSITORY" \
    --arg upstream_version "$UPSTREAM_VERSION" \
    --arg upstream_base_revision "$UPSTREAM_BASE_REVISION" \
    --argjson postgres_major "$PG_MAJOR" \
    --arg postgres_version "$pg_version" \
    --arg architecture "$TARGET_ARCH" \
    --arg build_distribution "$BUILD_DISTRIBUTION" \
    --arg build_image "$BUILD_IMAGE" \
    --arg compiler "$compiler" \
    --arg cxx_standard "c++23" \
    --arg build_timestamp "$(date -u -d "@${SOURCE_DATE_EPOCH}" +%Y-%m-%dT%H:%M:%SZ)" \
    --arg glibc_min "$glibc_min" \
    --arg openssl_min "$openssl_min" \
    --arg curl_abi "$curl_abi" \
    --argjson libraries "$needed_json" \
    --argjson required_packages "$required_packages" \
    --arg artifact_name "$artifact_name" \
    '{
        schema_version: 1,
        "module": $module_name,
        version: $version,
        source: {
            repository: $source_repository,
            commit: $source_commit,
            upstream_repository: $upstream_repository,
            upstream_version: $upstream_version,
            upstream_base_revision: $upstream_base_revision
        },
        postgres: {
            major: $postgres_major,
            build_version: $postgres_version
        },
        build: {
            architecture: $architecture,
            distribution: $build_distribution,
            image: $build_image,
            compiler: $compiler,
            cxx_standard: $cxx_standard,
            timestamp: $build_timestamp
        },
        runtime: {
            glibc_min: $glibc_min,
            openssl_min: (if $openssl_min == "" then null else $openssl_min end),
            curl_abi: $curl_abi,
            libraries: $libraries,
            required_packages: { debian: $required_packages }
        },
        artifact: {
            name: $artifact_name,
            layout: ["lib/pg_oidc_validator.so", "LICENSE", "README.md", "BUILD-INFO.json"]
        }
    }' >"$OUT_DIR/stage/BUILD-INFO.json"

(
    cd "$OUT_DIR/stage"
    tar --sort=name --owner=0 --group=0 --numeric-owner \
        --mtime="@${SOURCE_DATE_EPOCH}" \
        -cf - BUILD-INFO.json LICENSE README.md lib | gzip -9n \
        >"$OUT_DIR/${artifact_name}"
)

(
    cd "$OUT_DIR"
    sha256sum "$artifact_name" >"${artifact_name}.sha256"
)

artifact_sha256=$(cut -d' ' -f1 "$OUT_DIR/${artifact_name}.sha256")

cat >"$OUT_DIR/metadata.env" <<EOF
VERSION=${VERSION}
PG_MAJOR=${PG_MAJOR}
TARGET_ARCH=${TARGET_ARCH}
ARTIFACT_NAME=${artifact_name}
ARTIFACT_SHA256=${artifact_sha256}
GLIBC_MIN=${glibc_min}
EOF

echo "artifact: ${artifact_name}"
echo "sha256:   ${artifact_sha256}"
echo "glibc:    >= ${glibc_min}"
echo "needed:   ${needed}"
