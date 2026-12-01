#!/usr/bin/env bash
# Print a machine-readable description of a shared library.
#
# The output is one key=value pair per line. ci/build.sh uses it to fill
# BUILD-INFO.json, ci/verify-artifact.sh uses it to gate a release.
set -euo pipefail

so=${1:?usage: elf-info.sh <shared-library>}

test -f "$so"
command -v readelf >/dev/null

machine=$(readelf -h "$so" | awk -F: '/Machine:/{gsub(/^ +/, "", $2); print $2; exit}')
case "$machine" in
"Advanced Micro Devices X86-64") arch=amd64 ;;
"AArch64") arch=arm64 ;;
*) arch="unknown" ;;
esac

needed=$(readelf -d "$so" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | paste -sd, -)
soname=$(readelf -d "$so" | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p' | head -1)
path_flags=$(readelf -d "$so" | grep -E '\((RPATH|RUNPATH)\)' | sed 's/^ *//' || true)

glibc_versions=$(readelf --version-info "$so" | grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/GLIBC_//' | sort -uV || true)
glibc_min=$(printf '%s\n' "$glibc_versions" | grep -v '^$' | tail -1 || true)

openssl_versions=$(readelf --version-info "$so" | grep -oE 'OPENSSL_[0-9]+\.[0-9]+\.[0-9]+' | sort -uV || true)
openssl_min=$(printf '%s\n' "$openssl_versions" | grep -v '^$' | tail -1 || true)

cxx_runtime=$(readelf --version-info "$so" | grep -oE '(GLIBCXX|CXXABI)_[0-9.]+' | sort -uV | paste -sd, - || true)
curl_abi=$(readelf --version-info "$so" | grep -oE 'CURL_[A-Z]+_[0-9]+' | sort -uV | paste -sd, - || true)

size_bytes=$(stat -c %s "$so")

printf 'arch=%q\n' "$arch"
printf 'machine=%q\n' "$machine"
printf 'soname=%q\n' "$soname"
printf 'size_bytes=%q\n' "$size_bytes"
printf 'needed=%q\n' "$needed"
printf 'glibc_min=%q\n' "$glibc_min"
printf 'openssl_min=%q\n' "$openssl_min"
printf 'curl_abi=%q\n' "$curl_abi"
printf 'cxx_runtime=%q\n' "$cxx_runtime"
printf 'path_flags=%q\n' "$path_flags"
