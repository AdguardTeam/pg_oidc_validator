# syntax=docker/dockerfile:1
#
# PostgreSQL 18 image with pg_oidc_validator, based on the CloudNativePG image.
#
# Build from the repository root:
#   docker build -t registry.example.com/postgres-oidc:18 \
#     -f examples/cloudnativepg/Dockerfile .
#
ARG PG_MAJOR=18

FROM ghcr.io/cloudnative-pg/postgresql:${PG_MAJOR}-bookworm AS build
ARG PG_MAJOR

USER root

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        pkg-config \
        postgresql-server-dev-${PG_MAJOR} \
        libcurl4-openssl-dev \
        libkrb5-dev \
        libssl-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /build

COPY Makefile meson.build ./
COPY jwt-cpp ./jwt-cpp
COPY src ./src

RUN make -j"$(nproc)" USE_PGXS=1 \
      PG_CONFIG=/usr/lib/postgresql/${PG_MAJOR}/bin/pg_config \
    && install -m 0755 pg_oidc_validator.so /module.so

FROM ghcr.io/cloudnative-pg/postgresql:${PG_MAJOR}-bookworm
ARG PG_MAJOR

USER root

# The module links libcurl for OIDC discovery and JWKS retrieval. The C++
# runtime is linked statically by the Makefile, so no other dependency is added.
RUN apt-get update \
    && apt-get install -y --no-install-recommends libcurl4 \
    && rm -rf /var/lib/apt/lists/*

COPY --from=build /module.so /usr/lib/postgresql/${PG_MAJOR}/lib/pg_oidc_validator.so

USER postgres
