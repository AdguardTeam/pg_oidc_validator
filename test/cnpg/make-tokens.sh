#!/usr/bin/env bash
# Mint the tokens used by test/cnpg/run-extension-image.sh and write a single env
# file. Run this on the host, next to a provider started by
# test/integration/start-mock.sh.
#
# Usage: make-tokens.sh <provider-workdir> <output-env-file> <validator-version>
set -euo pipefail

work=${1:?provider work directory}
out=${2:?output env file}
version=${3:?validator version}

# shellcheck disable=SC1091
source "$work/provider.env"

mint() {
    local provider=$1
    shift
    curl -fsS --cacert "$CA_CERT" --get "$provider/mint" --data "$*"
}

{
    echo "PROVIDER_A=$PROVIDER_A"
    echo "PROVIDER_B=$PROVIDER_B"
    echo "PROVIDER_C=$PROVIDER_C"
    # Paths are relative to TEST_DIR inside the container.
    echo "CA_CERT=certs/ca.crt"
    echo "SERVER_CERT=certs/server.crt"
    echo "SERVER_KEY=certs/server.key"
    echo "VALIDATOR_VERSION=$version"
    printf 'TOKEN_ALICE=%s\n' "$(mint "$PROVIDER_A" "email=alice@example.com&scope=pgscope")"
    printf 'TOKEN_BOB=%s\n' "$(mint "$PROVIDER_B" "email=bob@example.com&scope=pgscope")"
    printf 'TOKEN_CAROL=%s\n' "$(mint "$PROVIDER_A" "alg=ES256&email=carol@example.com&scope=pgscope")"
    printf 'TOKEN_EVE=%s\n' "$(mint "$PROVIDER_C" "email=eve@example.com&include_scope=0")"
} >"$out"
