#!/usr/bin/env bash
# Generate GitHub Release notes from CHANGELOG.md and the packaged artifacts.
#
# Usage: ci/release-notes.sh <version> <tag> <sums-file> <asset-dir> <output>
#       [<image-digests-file>]
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
version=${1:?version}
tag=${2:?tag}
sums=${3:?SHA256SUMS}
assets=${4:?asset directory}
output=${5:?output file}
image_digests=${6:-}

section=$(
    awk -v heading="## [${version}]" '
        index($0, heading) == 1 { found = 1; print; next }
        found && /^## / { exit }
        found { print }
    ' "$root/CHANGELOG.md"
)

if [ -z "$section" ]; then
    echo "CHANGELOG.md has no section for ${version}" >&2
    exit 1
fi

{
    echo "$section"
    echo
    echo "## Release artifacts"
    echo
    echo "| Artifact | Size | SHA-256 |"
    echo "| --- | --- | --- |"
    while read -r sha name; do
        name=${name#\*}
        size=$(wc -c <"${assets}/${name}" | tr -d ' ')
        echo "| \`${name}\` | ${size} bytes | \`${sha}\` |"
    done <"$sums"
    echo
    echo "## Runtime requirements"
    echo
    echo "- Linux amd64 and arm64, glibc 2.32 or newer (Debian 12 bookworm baseline)."
    echo "- \`libcurl4\`, \`libssl3\`, \`libc6\`, \`libgcc-s1\`. The network stack uses libcurl,"
    echo "  the JWT verifier uses the OpenSSL 3 library that PostgreSQL already loads."
    echo "- PostgreSQL 18 with OAuth validator support."
    echo
    echo "## Install"
    echo
    echo '```sh'
    echo "archive=pg_oidc_validator-v${version}-pg18-linux-amd64.tar.gz"
    echo "base=${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:-AdguardTeam/pg_oidc_validator}/releases/download/${tag}"
    echo "curl -fsSLO \"\${base}/\${archive}\""
    echo "curl -fsSLO \"\${base}/SHA256SUMS\""
    echo "sha256sum -c SHA256SUMS --ignore-missing"
    # shellcheck disable=SC2016 # the generated notes must contain the literal $()
    echo 'tmp=$(mktemp -d)'
    echo "tar -xzf \"\${archive}\" -C \"\$tmp\""
    echo "install -m 0755 \"\$tmp/lib/pg_oidc_validator.so\" \"\$(pg_config --pkglibdir)/pg_oidc_validator.so\""
    # shellcheck disable=SC2016
    echo 'rm -rf "$tmp"'
    echo '```'
    echo
    echo "Set \`oauth_validator_libraries=pg_oidc_validator\` and add an \`oauth\` line to"
    echo "\`pg_hba.conf\`. See the README for details."
    echo
    echo "## CloudNativePG extension image"
    echo
    echo "\`\`\`text"
    echo "ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v${version}"
    echo "\`\`\`"
    echo
    echo "The image contains the validator and release metadata."
    if [ -d "${assets}/extension/rootfs-linux-amd64/system" ]; then
        echo "The CloudNativePG PostgreSQL 18 image does not provide some of the"
        echo "runtime libraries, so the image ships them in \`system/\`."
        echo "Mount it with \`spec.postgresql.extensions\` and set"
        echo "\`ld_library_path: [system]\`. See \`docs/CNPG.md\`."
    else
        echo "The image needs no additional runtime library. Mount it with"
        echo "\`spec.postgresql.extensions\` and omit \`ld_library_path\`."
        echo "See \`docs/CNPG.md\`."
    fi
    echo
    if [ -n "$image_digests" ] && [ -f "$image_digests" ]; then
        echo "Image digests:"
        echo
        echo '```text'
        cat "$image_digests"
        echo '```'
        echo
    fi
    echo "Artifacts carry GitHub build provenance. Verify with \`gh attestation verify <file> --repo ${GITHUB_REPOSITORY:-AdguardTeam/pg_oidc_validator}\`."
} >"$output"
