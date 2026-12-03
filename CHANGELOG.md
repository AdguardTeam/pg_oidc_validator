# Changelog

## [Unreleased]

## [1.1.0-adg.3] - 2026-12-03

### Added

- `identity_claims` on a `pg_oidc_validator.issuers` entry. Multi-issuer mode
  can now compose the authenticated identity from several verified string
  claims, joined with `:` and prefixed by the issuer name. This supports
  providers whose `sub` claim is not readable, such as Vault identity tokens,
  without an API lookup per workload. Claim values may contain spaces, and an
  explicit `["sub"]` behaves identically to omitting the field. A Kubernetes
  issuer must use `sub`.

## [1.1.0-adg.2] - 2026-12-02

### Added

- Multi-issuer validation for Kubernetes projected ServiceAccount tokens:
  `pg_oidc_validator.issuers` lists explicitly trusted issuers with their JWKS
  endpoint, audiences, and an optional trust profile.
- Issuer-qualified authenticated identities (`<issuer name>:<subject>`) that
  keep workloads from different clusters apart.
- Mandatory audience validation, clock skew configuration, and checks of the
  Kubernetes ServiceAccount subject and `kubernetes.io` claims.
- Issuer-scoped JWKS caching with key rotation, stale key limits, refresh
  throttling, and a bounded wait for concurrent refreshes.
- `pg_oidc_validator.ca_bundle` for private certificate authorities, and
  `pg_oidc_validator.http_timeout` for OIDC requests.
- Versioned release archives for PostgreSQL 18 on Linux `amd64` and
  `arm64`, with SHA-256 checksums, build metadata, and provenance
  attestations.
- A minimal multi-architecture OCI extension image for the CloudNativePG
  ImageVolume extension mechanism. It contains the validator, the runtime
  libraries that the CloudNativePG PostgreSQL 18 image does not provide,
  and release metadata. It has no shell, no PostgreSQL binaries, and no
  entrypoint.
- Container and Kubernetes tests for the extension image. The Kubernetes
  test uses `spec.postgresql.extensions` and the unmodified official
  PostgreSQL image.

### Changed

- Release archives and the CloudNativePG extension image now target Debian 13
  (trixie) instead of Debian 12 (bookworm). The extension image tag is
  `18-trixie-v<version>`.
- The HTTP client accepts only `http`, `https`, and `file` URLs, follows no
  redirects, limits the response size, and stops on interrupts.
- `delegate_ident_mapping` in `pg_hba.conf` is rejected, because the module
  never authorizes the requested role itself.
- The version reported by `pg_get_loaded_modules()` now matches the
  release version of the archive.
- Release builds link libcrypto explicitly and export only the
  PostgreSQL entry points.
- CloudNativePG deployments use the OCI extension image instead of a
  custom PostgreSQL image. The GitHub Release archives stay available for
  other installations.

### Security

- Multi-issuer mode accepts only asymmetric signature algorithms and never
  imports symmetric keys from a JWKS.

### Fixed

- HTTP responses with `Cache-Control: no-store` or `no-cache` are never
  cached, including when the same header line also has `max-age`. A
  non-cacheable JWKS response invalidates the cached key set and releases
  the refresh slot, so removed keys stop working and later logins still
  fetch the current key set.
- HTTP responses that carry `Cache-Control: max-age` are now cached. The
  header callback no longer clears the parsed value on a later header
  line.
- Removing an expired shared-memory cache entry no longer deadlocks the
  backend that found the expired entry.
- Release jobs use the preflight-verified commit and refuse to publish if
  the tag moved.

## [1.1.0]

### Added

- PostgreSQL 19 support
- Support for discovery URL override (Mark Bøgelund)
- Allow users to specify `scope` as the empty string to opt out of scope validation

### Fixed

- Fixed build failures on GCC 11 (Devrim Gunduz)

## 1.0.0

### Added

- Library name and version is now in the `pg_get_loaded_modules()` output
- Possibility to specify `USE_LIBCXX` to dynamically link to `libstdc++`

## Fixed

- Crash due to DSA not being pinned
- Detach HTTP cache before shmem_exit

## 0.2

### Added

- Caching of HTTP requests
- A sample Docker Compose configuration

## 0.1

Initial version
