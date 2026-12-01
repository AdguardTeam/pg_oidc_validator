# syntax=docker/dockerfile:1
#
# Build environment for release artifacts.
#
# The base image is Debian 12 (bookworm), the same userspace as the tested
# CloudNativePG PostgreSQL 18 image. Do not build release artifacts on a newer
# distribution: the resulting shared library would require newer glibc symbols
# and would fail to load in the target image.
#
# The digest pins the exact index image used for a build. Update it in
# ci/cnpg-images.env only together with the validation matrix.
ARG BASE_IMAGE=debian:bookworm@sha256:1d04200c2ece1d4d75a2a6f8e11ebce7d86a2ae28b34bb2c9cbb3ee9f4953e75
FROM ${BASE_IMAGE}

ARG PG_MAJOR=18

ENV DEBIAN_FRONTEND=noninteractive
ENV PG_MAJOR=${PG_MAJOR}

RUN set -eux; \
    if ! apt-get -o Acquire::Retries=5 update; then \
        apt-get -o Acquire::Retries=5 update -o Acquire::AllowInsecureRepositories=true; \
        apt-get install -y --allow-unauthenticated debian-archive-keyring; \
        apt-get -o Acquire::Retries=5 update; \
    fi; \
    apt-get -o Acquire::Retries=5 install -y --no-install-recommends \
        binutils \
        build-essential \
        ca-certificates \
        curl \
        file \
        git \
        gnupg \
        jq \
        libcurl4-openssl-dev \
        libkrb5-dev \
        libssl-dev \
        pkg-config; \
    install -d /usr/share/postgresql-common/pgdg; \
    curl --retry 5 --retry-delay 2 --retry-all-errors -fsSL \
        https://www.postgresql.org/media/keys/ACCC4CF8.asc \
        -o /usr/share/postgresql-common/pgdg/apt.postgresql.org.asc; \
    . /etc/os-release; \
    echo "deb [signed-by=/usr/share/postgresql-common/pgdg/apt.postgresql.org.asc] https://apt.postgresql.org/pub/repos/apt ${VERSION_CODENAME}-pgdg main ${PG_MAJOR}" \
        > /etc/apt/sources.list.d/pgdg.list; \
    apt-get -o Acquire::Retries=5 update; \
    apt-get -o Acquire::Retries=5 install -y --no-install-recommends \
        "postgresql-server-dev-${PG_MAJOR}" \
        libpq-dev; \
    rm -rf /var/lib/apt/lists/*; \
    pg_config --version

WORKDIR /src
