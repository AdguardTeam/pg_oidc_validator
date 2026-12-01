# Changelog

## [Unreleased]

### Added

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

- The version reported by `pg_get_loaded_modules()` now matches the
  release version of the archive.
- Release builds link libcrypto explicitly and export only the
  PostgreSQL entry points.
- CloudNativePG deployments use the OCI extension image instead of a
  custom PostgreSQL image. The GitHub Release archives stay available for
  other installations.

### Fixed

- HTTP responses that carry `Cache-Control: max-age` are now cached. The
  header callback no longer clears the parsed value on a later header
  line.
- Removing an expired shared-memory cache entry no longer deadlocks the
  backend that found the expired entry.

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
