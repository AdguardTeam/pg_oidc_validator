# syntax=docker/dockerfile:1
#
# Minimal CloudNativePG extension image for pg_oidc_validator.
#
# The filesystem is staged by ci/package-extension.sh from the validated
# release archive of the same architecture. It contains the validator, the
# shared libraries that the target PostgreSQL image does not provide, and
# release metadata. It contains no operating system, no PostgreSQL binaries
# and no entrypoint.
#
# Build (the context is the staging directory):
#   docker buildx build --platform linux/amd64 \
#     --build-arg VERSION=1.1.0-adg.1 \
#     -f ci/extension.Dockerfile dist/extension
FROM scratch

ARG TARGETARCH
ARG VERSION=unknown
ARG PG_MAJOR=18
ARG DISTRIBUTION=bookworm
ARG SOURCE_URL=https://github.com/AdguardTeam/pg_oidc_validator
ARG REVISION=unknown
ARG CNPG_IMAGE=unknown
ARG CREATED=1970-01-01T00:00:00Z

LABEL org.opencontainers.image.title="pg_oidc_validator" \
      org.opencontainers.image.description="PostgreSQL OAuth validator module for CloudNativePG ImageVolume extensions" \
      org.opencontainers.image.url="${SOURCE_URL}" \
      org.opencontainers.image.source="${SOURCE_URL}" \
      org.opencontainers.image.documentation="${SOURCE_URL}/blob/main/docs/CNPG.md" \
      org.opencontainers.image.version="${VERSION}" \
      org.opencontainers.image.revision="${REVISION}" \
      org.opencontainers.image.licenses="Apache-2.0" \
      org.opencontainers.image.created="${CREATED}" \
      org.opencontainers.image.base.name="scratch" \
      io.cloudnativepg.image.base.name="${CNPG_IMAGE}" \
      io.cloudnativepg.image.base.pgmajor="${PG_MAJOR}" \
      io.cloudnativepg.image.base.os="${DISTRIBUTION}"

COPY rootfs-linux-${TARGETARCH}/ /

USER 65532:65532
