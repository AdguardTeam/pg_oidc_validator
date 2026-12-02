#!/usr/bin/env bash
# Resolve the runtime shared libraries of the validator module against the
# libraries of the target PostgreSQL image.
#
# Run this script inside the build image, where the module was linked. It
# copies only the libraries that the target image does not provide, plus their
# transitive dependencies, into the extension image's "system" directory.
#
# Usage:
#   collect-system-libs.sh --module <so> --provided <file> --dest <dir>
#       [--report <json>] [--licenses <dir>]
#
#   <file> lists one SONAME per line, as reported by "ldconfig -p" inside the
#   target image. An empty file is valid: it means the target image provides no
#   library that the module needs.
set -euo pipefail

module=""
provided=""
dest=""
report=""
licenses=""

while [ $# -gt 0 ]; do
    case "$1" in
    --module) module=${2:?}; shift 2 ;;
    --provided) provided=${2:?}; shift 2 ;;
    --dest) dest=${2:?}; shift 2 ;;
    --report) report=${2:?}; shift 2 ;;
    --licenses) licenses=${2:?}; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

for value in module provided dest; do
    if [ -z "${!value}" ]; then
        echo "missing required argument: ${value}" >&2
        exit 2
    fi
done

test -f "$module"
test -f "$provided"
command -v readelf >/dev/null
command -v ldconfig >/dev/null

mkdir -p "$dest"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ldconfig -p >"$work/ldconfig.txt"

declare -A target_has=()
while read -r name; do
    [ -n "$name" ] || continue
    target_has["$name"]=1
done <"$provided"

# soname -> path in the build image
resolve() {
    awk -v wanted="$1" '$1 == wanted { print $NF; exit }' "$work/ldconfig.txt"
}

needed_of() {
    readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'
}

soname_of() {
    readelf -d "$1" | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p' | head -1
}

# glibc, the dynamic loader and the crypto stack belong to the PostgreSQL
# image. Bundling a second copy of any of them would conflict with the
# libraries already loaded into the server process.
forbidden() {
    case "$1" in
    libc.so.* | ld-linux*.so.* | ld64.so.* | libm.so.* | libdl.so.* | libpthread.so.* | librt.so.* | \
        libresolv.so.* | libnsl.so.* | libutil.so.* | libcrypt.so.* | libssl.so.* | libcrypto.so.*)
        return 0
        ;;
    *) return 1 ;;
    esac
}

declare -A seen=() origin=()
queue=()
mapfile -t deps < <(needed_of "$module")
queue+=("${deps[@]}")

while [ "${#queue[@]}" -gt 0 ]; do
    name=${queue[0]}
    queue=("${queue[@]:1}")

    [ -n "$name" ] || continue
    if [ -n "${seen[$name]:-}" ]; then
        continue
    fi
    seen["$name"]=1

    if [ -n "${target_has[$name]:-}" ]; then
        continue
    fi

    if forbidden "$name"; then
        echo "target image does not provide ${name}; refusing to bundle a system or crypto library" >&2
        exit 1
    fi

    source_path=$(resolve "$name")
    if [ -z "$source_path" ]; then
        echo "cannot resolve ${name}: missing from the build image and from the target image" >&2
        exit 1
    fi

    real=$(readlink -f "$source_path")
    test -f "$real"
    cp -a --no-preserve=ownership "$real" "$dest/$(basename "$real")"
    origin["$(basename "$real")"]=$real

    current=$source_path
    while [ -L "$current" ]; do
        if [ "$current" != "$real" ]; then
            cp -a --no-dereference --no-preserve=ownership "$current" "$dest/$(basename "$current")"
        fi
        current=$(readlink -f "$current")
    done

    mapfile -t deps < <(needed_of "$real")
    queue+=("${deps[@]}")
done

# A symlink that escapes the system directory would not work on the read-only
# mounted volume. A link to a missing file would hide a packaging error.
while IFS= read -r -d '' link; do
    resolved=$(readlink -f "$link")
    case "$resolved" in
    "$dest"/*) ;;
    *)
        echo "system library symlink ${link} points outside ${dest}" >&2
        exit 1
        ;;
    esac
    test -f "$resolved"
done < <(find "$dest" -type l -print0)

chmod 0755 "$dest"
find "$dest" -type f -exec chmod 0644 {} +

libraries_json="[]"
entries="$work/libraries.jsonl"
: >"$entries"

for basename_file in "${!origin[@]}"; do
    source_file=${origin[$basename_file]}
    soname=$(soname_of "$dest/$basename_file")
    if [ -z "$soname" ]; then
        soname=$basename_file
    fi
    package=$(dpkg -S "$source_file" 2>/dev/null | awk -F': ' 'NR == 1 { print $1 }' | cut -d: -f1 || true)
    package_version=""
    if [ -n "$package" ]; then
        package_version=$(dpkg-query -W -f='${Version}' "$package" 2>/dev/null || true)
        if [ -n "$licenses" ] && [ -f "/usr/share/doc/${package}/copyright" ]; then
            mkdir -p "${licenses}/${package}"
            cp -a --no-preserve=ownership "/usr/share/doc/${package}/copyright" "${licenses}/${package}/copyright"
        fi
    fi
    jq -n \
        --arg soname "$soname" \
        --arg file "$basename_file" \
        --arg package "$package" \
        --arg package_version "$package_version" \
        --arg sha256 "$(sha256sum "$dest/$basename_file" | cut -d' ' -f1)" \
        --argjson size "$(stat -c %s "$dest/$basename_file")" \
        '{soname: $soname, file: $file, package: $package,
          package_version: $package_version, sha256: $sha256, size: $size}' >>"$entries"
done

if [ -s "$entries" ]; then
    libraries_json=$(jq -s 'sort_by(.soname)' "$entries")
fi
if [ -n "$report" ]; then
    mkdir -p "$(dirname "$report")"
    printf '%s\n' "$libraries_json" >"$report"
fi
if [ -n "$licenses" ] && [ -d "$licenses" ]; then
    chmod -R a+rX "$licenses"
fi

echo "bundled libraries: $(printf '%s\n' "$libraries_json" | jq -r 'length')"
while IFS= read -r -d '' entry; do
    echo "  $(basename "$entry")"
done < <(find "$dest" -mindepth 1 -maxdepth 1 -print0 | sort -z)
