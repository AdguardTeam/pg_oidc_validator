# syntax=docker/dockerfile:1
#
# Example: add pg_oidc_validator to a CloudNativePG PostgreSQL 18 image without
# compiling the module inside the image build.
#
# Build:
#   docker build \
#     --build-arg VALIDATOR_VERSION=1.1.0-adg.1 \
#     --build-arg TARGETARCH=amd64 \
#     -f docker/cnpg/Dockerfile -t pg-oidc-cnpg:18.7 .
#
# The default base image is the exact image and digest validated in CI. Replace
# it only with an image from ci/cnpg-images.env or after running
# test/cnpg/run-in-container.sh against the new image.
#
# For a private fork, pass the token as a BuildKit secret so it never lands in
# an image layer:
#   docker build --secret id=github_token,src="$TOKEN_FILE" ...
ARG CNPG_IMAGE=ghcr.io/cloudnative-pg/postgresql:18.7-standard-bookworm@sha256:16127a86b16cfb45269aec7c1be34e4d29d347ef505745941aabb2767879b25a
FROM ${CNPG_IMAGE}

USER root

ARG VALIDATOR_VERSION=1.1.0-adg.1
ARG PG_MAJOR=18
ARG TARGETOS=linux
ARG TARGETARCH
ARG RELEASE_BASE_URL=https://github.com/AdguardTeam/pg_oidc_validator/releases/download
# Optional: pin the archive hash explicitly instead of trusting SHA256SUMS.
ARG VALIDATOR_ARCHIVE_SHA256=

RUN --mount=type=secret,id=github_token,required=false \
    set -eux; \
    apt-get -o Acquire::Retries=5 update; \
    apt-get -o Acquire::Retries=5 install -y --no-install-recommends ca-certificates curl libcurl4; \
    pkglibdir="$(pg_config --pkglibdir)"; \
    artifact="pg_oidc_validator-v${VALIDATOR_VERSION}-pg${PG_MAJOR}-${TARGETOS}-${TARGETARCH}.tar.gz"; \
    base="${RELEASE_BASE_URL}/v${VALIDATOR_VERSION}"; \
    tmp="$(mktemp -d)"; \
    cd "$tmp"; \
    if [ -f /run/secrets/github_token ]; then \
        set -- -H "Authorization: Bearer $(cat /run/secrets/github_token)"; \
    else \
        set --; \
    fi; \
    curl -fsSL --retry 5 --retry-all-errors "$@" -o "$artifact" "${base}/${artifact}"; \
    curl -fsSL --retry 5 --retry-all-errors "$@" -o SHA256SUMS "${base}/SHA256SUMS"; \
    if [ -n "${VALIDATOR_ARCHIVE_SHA256}" ]; then \
        echo "${VALIDATOR_ARCHIVE_SHA256}  ${artifact}" | sha256sum -c -; \
    else \
        awk -v f="$artifact" '$2 == f || $2 == "*" f' SHA256SUMS > SHA256SUMS.one; \
        test -s SHA256SUMS.one; \
        sha256sum -c SHA256SUMS.one; \
    fi; \
    tar -xzf "$artifact"; \
    install -m 0755 lib/pg_oidc_validator.so "${pkglibdir}/pg_oidc_validator.so"; \
    cd /; \
    rm -rf "$tmp"; \
    apt-get purge -y --auto-remove curl; \
    rm -rf /var/lib/apt/lists/*

# Restore the non-root user of the CloudNativePG image and leave its
# entrypoint, command and execution model untouched. The operator starts
# PostgreSQL as this user.
USER postgres
