#!/usr/bin/env bash
# Install the native test dependencies on a Debian or Ubuntu runner.
#
# Installs PostgreSQL 18 from PGDG, the module build dependencies, libpq
# headers for src/oauth_conn_test.cpp, and the Python packages used by the
# mock OIDC provider in test/integration.
set -euo pipefail

PG_MAJOR=${PG_MAJOR:-18}

SUDO=""
if [ "$(id -u)" -ne 0 ]; then
    SUDO="sudo"
fi

# shellcheck source=/dev/null
. /etc/os-release
codename=${VERSION_CODENAME}

$SUDO install -d /usr/share/postgresql-common/pgdg
curl --retry 5 --retry-delay 2 --retry-all-errors -fsSL \
    https://www.postgresql.org/media/keys/ACCC4CF8.asc |
    $SUDO tee /usr/share/postgresql-common/pgdg/apt.postgresql.org.asc >/dev/null
echo "deb [signed-by=/usr/share/postgresql-common/pgdg/apt.postgresql.org.asc] https://apt.postgresql.org/pub/repos/apt ${codename}-pgdg main ${PG_MAJOR}" |
    $SUDO tee /etc/apt/sources.list.d/pgdg.list >/dev/null

$SUDO apt-get -o Acquire::Retries=5 update
$SUDO apt-get -o Acquire::Retries=5 install -y --no-install-recommends \
    build-essential \
    curl \
    jq \
    libcurl4-openssl-dev \
    libkrb5-dev \
    libpq-dev \
    libssl-dev \
    "postgresql-${PG_MAJOR}" \
    "postgresql-server-dev-${PG_MAJOR}" \
    python3 \
    python3-cryptography \
    python3-jwt \
    openssl

pg_config --version
