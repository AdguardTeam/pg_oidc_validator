#!/usr/bin/env bash
# Print one field of the CloudNativePG image entry from ci/cnpg-images.env.
#
# Usage: cnpg-image.sh <name-or-userspace> [name|image|userspace|distribution]
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
selector=${1:?usage: cnpg-image.sh <name-or-userspace> [field]}
field=${2:-image}

# shellcheck disable=SC1091
source "$root/ci/cnpg-images.env"

while IFS='|' read -r name image userspace distribution; do
    [ -n "$name" ] || continue
    if [ "$selector" = "$name" ] || [ "$selector" = "$userspace" ] || [ "$selector" = "$distribution" ]; then
        case "$field" in
        name) printf '%s\n' "$name" ;;
        image) printf '%s\n' "$image" ;;
        userspace) printf '%s\n' "$userspace" ;;
        distribution) printf '%s\n' "$distribution" ;;
        *)
            echo "unknown field: ${field}" >&2
            exit 2
            ;;
        esac
        exit 0
    fi
done <<<"$CNPG_IMAGES"

echo "no CloudNativePG image matches ${selector}" >&2
exit 1
