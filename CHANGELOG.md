# Changelog

## [Unreleased]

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
- Unit tests for configuration, JWKS, and claim validation, and PostgreSQL 18
  integration tests with pre-issued tokens.

### Changed

- The HTTP client accepts only `http`, `https`, and `file` URLs, follows no
  redirects, limits the response size, and stops on interrupts.
- `delegate_ident_mapping` in `pg_hba.conf` is rejected, because the module
  never authorizes the requested role itself.

### Security

- Multi-issuer mode accepts only asymmetric signature algorithms and never
  imports symmetric keys from a JWKS.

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
