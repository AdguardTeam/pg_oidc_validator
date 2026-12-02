#!/usr/bin/env bash
# Gate the staged CloudNativePG extension image filesystem.
#
# The checks are deliberately strict: the image must contain the validator,
# the runtime libraries that the target PostgreSQL image does not provide, and
# release metadata only.
#
# Usage:
#   verify-extension.sh --rootfs <dir> --version <ver> --pg-major <n>
#       --arch <amd64|arm64> [--artifact <tar.gz>] [--expect-system auto|yes|no]
#       [--distribution <bookworm>]
set -euo pipefail

rootfs=""
version=""
pg_major=""
arch=""
artifact=""
expect_system="auto"
distribution=""

while [ $# -gt 0 ]; do
    case "$1" in
    --rootfs) rootfs=${2:?}; shift 2 ;;
    --version) version=${2:?}; shift 2 ;;
    --pg-major) pg_major=${2:?}; shift 2 ;;
    --arch) arch=${2:?}; shift 2 ;;
    --artifact) artifact=${2:?}; shift 2 ;;
    --expect-system) expect_system=${2:?}; shift 2 ;;
    --distribution) distribution=${2:?}; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

for value in rootfs version pg_major arch; do
    if [ -z "${!value}" ]; then
        echo "missing required argument: ${value}" >&2
        exit 2
    fi
done

fail() {
    echo "verification failed: $*" >&2
    exit 1
}

mode() {
    if stat -c %a "$1" >/dev/null 2>&1; then
        stat -c %a "$1"
    else
        stat -f %Lp "$1"
    fi
}

executable_files() {
    if find "$1" -maxdepth 0 -perm /111 >/dev/null 2>&1; then
        find "$1" -type f -perm /111
    else
        find "$1" -type f -perm +111
    fi
}

total_size() {
    find "$1" -type f -exec wc -c {} + | awk '$2 != "total" { total += $1 } END { print total + 0 }'
}

top_entries() {
    find "$1" -mindepth 1 -maxdepth 1 | sed 's|^.*/||'
}

test -d "$rootfs"
rootfs=$(cd "$rootfs" && pwd)

top_level=$(top_entries "$rootfs" | sort)
for entry in $top_level; do
    case "$entry" in
    lib | LICENSE | BUILD-INFO.json | system | licenses) ;;
    *) fail "unexpected top-level entry: ${entry}" ;;
    esac
done

for entry in lib LICENSE BUILD-INFO.json; do
    printf '%s\n' "$top_level" | grep -qx "$entry" || fail "missing ${entry}"
done

lib_entries=$(top_entries "$rootfs/lib" | sort)
[ "$lib_entries" = "pg_oidc_validator.so" ] ||
    fail "lib must contain only pg_oidc_validator.so, found: $(printf '%s' "$lib_entries" | paste -sd, -)"
test -f "$rootfs/lib/pg_oidc_validator.so"

has_system=no
if [ -d "$rootfs/system" ]; then
    has_system=yes
fi
if [ "$expect_system" = yes ] && [ "$has_system" = no ]; then
    fail "system directory is required but missing"
fi
if [ "$expect_system" = no ] && [ "$has_system" = yes ]; then
    fail "system directory must be absent"
fi

if [ "$has_system" = yes ]; then
    if find "$rootfs/system" -mindepth 1 -type d | grep -q .; then
        fail "system must not contain subdirectories"
    fi
    while IFS= read -r -d '' entry; do
        name=$(basename "$entry")
        case "$name" in
        libc.so* | ld-linux* | ld64.so* | libm.so* | libdl.so* | libpthread.so* | libssl.so* | libcrypto.so*)
            fail "system must not bundle ${name}"
            ;;
        esac
        if [ -L "$entry" ]; then
            resolved=$(readlink -f "$entry")
            case "$resolved" in
            "$rootfs/system"/*) ;;
            *) fail "system symlink ${name} escapes the system directory" ;;
            esac
            [ -f "$resolved" ] || fail "system symlink ${name} is broken"
        elif [ -f "$entry" ]; then
            [ "$(mode "$entry")" = "644" ] || fail "system file ${name} must have mode 0644"
            [ -r "$entry" ] || fail "system file ${name} is not readable"
        else
            fail "unexpected entry in system: ${name}"
        fi
    done < <(find "$rootfs/system" -mindepth 1 -print0)
fi

if [ -d "$rootfs/licenses" ]; then
    while IFS= read -r -d '' entry; do
        [ -d "$entry" ] || [ -f "$entry" ] || fail "unexpected license entry: ${entry}"
    done < <(find "$rootfs/licenses" -mindepth 1 -print0)
fi

if executable_files "$rootfs" | grep -q .; then
    fail "the image must not contain executable files"
fi
if [ "$(mode "$rootfs")" != "755" ]; then
    fail "root directory must have mode 0755"
fi
while IFS= read -r -d '' dir; do
    [ "$(mode "$dir")" = "755" ] || fail "directory ${dir} must have mode 0755"
done < <(find "$rootfs" -mindepth 1 -type d -print0)
while IFS= read -r -d '' file; do
    [ "$(mode "$file")" = "644" ] || fail "file ${file} must have mode 0644"
done < <(find "$rootfs" -type f -print0)

if find "$rootfs" -iname '*.control' -o -iname '*.sql' | grep -q .; then
    fail "the image must not contain extension control files or SQL scripts"
fi

jq -e \
    --arg version "$version" \
    --argjson pg_major "$pg_major" \
    --arg arch "$arch" \
    --arg distribution "$distribution" \
    '.schema_version == 1 and
     .module == "pg_oidc_validator" and
     .version == $version and
     .postgres.major == $pg_major and
     .build.architecture == $arch and
     .extension.name == "oidc-validator" and
     .extension.postgres_major == $pg_major and
     .extension.architecture == $arch and
     .extension.binary.path == "lib/pg_oidc_validator.so" and
     .source.commit == .extension.source_commit and
     (.extension.source_commit | test("^[0-9a-f]{40}$")) and
     (.extension.artifact.sha256 | test("^[0-9a-f]{64}$")) and
     (.extension.target_image | test(":[^/:]+@sha256:[0-9a-f]{64}$")) and
     (.extension | has("system_libraries")) and
     ($distribution == "" or .extension.distribution == $distribution)
     ' "$rootfs/BUILD-INFO.json" >/dev/null || fail "BUILD-INFO.json is incomplete or inconsistent"

declared_sha=$(jq -r '.extension.binary.sha256' "$rootfs/BUILD-INFO.json")
actual_sha=$(sha256sum "$rootfs/lib/pg_oidc_validator.so" | cut -d' ' -f1)
[ "$declared_sha" = "$actual_sha" ] || fail "binary sha256 ${actual_sha} does not match BUILD-INFO.json"

if [ -n "$artifact" ]; then
    test -f "$artifact"
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    tar -xzf "$artifact" -C "$tmp"
    archive_sha=$(sha256sum "$tmp/lib/pg_oidc_validator.so" | cut -d' ' -f1)
    [ "$archive_sha" = "$actual_sha" ] ||
        fail "binary in the image (${actual_sha}) and in the release archive (${archive_sha}) differ"
fi

if [ "$has_system" = yes ]; then
    declared_libs=$(jq -r '.extension.ld_library_path | join(",")' "$rootfs/BUILD-INFO.json")
    [ "$declared_libs" = "system" ] || fail "ld_library_path must be [system] when system exists"
    declared_files=$(jq -r '.extension.system_libraries[].file' "$rootfs/BUILD-INFO.json" | sort)
    [ -n "$declared_files" ] || fail "system directory exists but no library is recorded"
    actual_files=$(find "$rootfs/system" -type f | sed 's|^.*/||' | sort)
    [ "$declared_files" = "$actual_files" ] ||
        fail "system files and BUILD-INFO.json differ: $(printf '%s' "$actual_files" | paste -sd, -)"

    while IFS= read -r lib; do
        jq -e --arg soname "$lib" '.extension.system_libraries[] | select(.soname == $soname)' \
            "$rootfs/BUILD-INFO.json" >/dev/null || fail "system library ${lib} is not recorded in BUILD-INFO.json"
    done < <(find "$rootfs/system" -type l | sed 's|^.*/||' | sort)
else
    declared_libs=$(jq -r '.extension.ld_library_path | length' "$rootfs/BUILD-INFO.json")
    [ "$declared_libs" = "0" ] || fail "ld_library_path must be empty when system is absent"
fi

size_bytes=$(total_size "$rootfs")
[ "$size_bytes" -lt $((8 * 1024 * 1024)) ] || fail "unpacked image is ${size_bytes} bytes, limit is 8 MiB"

echo "verified extension image filesystem for linux/${arch}"
echo "  version:      ${version} (PostgreSQL ${pg_major})"
echo "  binary:       ${actual_sha}"
echo "  system:       ${has_system}"
echo "  system libs:  $(jq -r '[.extension.system_libraries[].soname] | join(",")' "$rootfs/BUILD-INFO.json")"
echo "  unpacked:     ${size_bytes} bytes"
