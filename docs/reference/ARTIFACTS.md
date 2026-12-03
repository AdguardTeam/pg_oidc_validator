# Release artifacts

## Naming

```text
pg_oidc_validator-v<version>-pg<major>-linux-<arch>.tar.gz
```

Examples:

```text
pg_oidc_validator-v1.1.0-adg.1-pg18-linux-amd64.tar.gz
pg_oidc_validator-v1.1.0-adg.1-pg18-linux-arm64.tar.gz
```

`<version>` is the downstream version without the leading `v`. `<major>` is
the PostgreSQL major version. `<arch>` is `amd64` or `arm64`.

The name contains the PostgreSQL major version because the archive is built
against that major's server headers and is only supported for that major.

An archive is not renamed and its assets are never replaced. A rebuild
produces a new downstream version.

## Layout

```text
lib/
    pg_oidc_validator.so
LICENSE
README.md
BUILD-INFO.json
```

The archive contains no headers, object files, test binaries, or build
scripts.

`LICENSE` is the Apache License 2.0 text from `LICENSE.txt`.

## BUILD-INFO.json

| Field | Meaning |
| --- | --- |
| `schema_version` | Metadata schema version, currently `1` |
| `module` | `pg_oidc_validator` |
| `version` | Downstream version |
| `source.repository` | Source repository URL |
| `source.commit` | Full source commit SHA |
| `source.upstream_repository` | Upstream repository URL |
| `source.upstream_version` | Upstream version this fork is based on |
| `source.upstream_base_revision` | Upstream commit SHA recorded in `ci/upstream.env` |
| `postgres.major` | PostgreSQL major version |
| `postgres.build_version` | Full `pg_config --version` string used for the build |
| `build.architecture` | `amd64` or `arm64` |
| `build.distribution` | Build userspace, for example `debian-13-trixie` |
| `build.image` | Base image reference and digest used for the build |
| `build.compiler` | Compiler version |
| `build.cxx_standard` | C++ standard used by the build |
| `build.timestamp` | Source commit timestamp in UTC |
| `runtime.glibc_min` | Highest glibc symbol version required |
| `runtime.openssl_min` | Highest OpenSSL symbol version required |
| `runtime.curl_abi` | libcurl symbol version namespace |
| `runtime.libraries` | Direct `DT_NEEDED` entries |
| `runtime.required_packages.debian` | Debian runtime packages |
| `artifact.name` | Archive file name |
| `artifact.layout` | Files in the archive |

## Checksums

Each release publishes one `SHA256SUMS` file with one line per archive:

```text
<sha256>  pg_oidc_validator-v1.1.0-adg.1-pg18-linux-amd64.tar.gz
<sha256>  pg_oidc_validator-v1.1.0-adg.1-pg18-linux-arm64.tar.gz
```

Verify a download with:

```sh
sha256sum -c SHA256SUMS --ignore-missing
```

## Provenance

GitHub build provenance attestations are attached to every archive. Verify a
file with:

```sh
gh attestation verify pg_oidc_validator-v1.1.0-adg.1-pg18-linux-amd64.tar.gz \
  --repo AdguardTeam/pg_oidc_validator
```

## Versioning

Downstream versions use this form:

```text
<upstream-base>-adg.<downstream-revision>
```

`<upstream-base>` equals `UPSTREAM_VERSION` in `ci/upstream.env`. The release
workflow rejects a tag whose base does not match.

Examples:

- `v1.1.0-adg.1` is the first AdGuard build on upstream 1.1.0.
- `v1.1.0-adg.2` adds downstream changes or rebuilds against a newer
  PostgreSQL 18 minor release.
- `v1.1.0-adg.3` adds `identity_claims` for multi-issuer identities.
- `v1.2.0-adg.1` starts from upstream 1.2.0.

This format sorts after the upstream tag and cannot collide with an upstream
release.

The version reported by `pg_get_loaded_modules()` is the same downstream
version string.

## Extension image

Each release also publishes a multi-architecture OCI image:

```text
ghcr.io/adguardteam/pg_oidc_validator:18-trixie-v<version>
ghcr.io/adguardteam/pg_oidc_validator:18-trixie
```

The versioned tag is immutable. The rolling tag points at the newest
PostgreSQL 18 trixie release. The image contains the same
`lib/pg_oidc_validator.so` as the archive for the same architecture.

Image layout:

```text
lib/pg_oidc_validator.so
system/<runtime libraries that the CNPG image does not provide>
licenses/<debian-package>/copyright
LICENSE
BUILD-INFO.json
```

`BUILD-INFO.json` is the archive metadata plus an `extension` object with the
target image, the per-architecture binary checksum, the archive checksum, the
runtime library list, and the `ld_library_path` value.

Image labels:

| Label | Meaning |
| --- | --- |
| `org.opencontainers.image.version` | Downstream version |
| `org.opencontainers.image.revision` | Source commit |
| `org.opencontainers.image.source` | Source repository |
| `org.opencontainers.image.licenses` | `Apache-2.0` |
| `io.cloudnativepg.image.base.name` | Tested CloudNativePG image |
| `io.cloudnativepg.image.base.pgmajor` | PostgreSQL major version |
| `io.cloudnativepg.image.base.os` | Target distribution |

The image index carries per-architecture annotations
`io.adguard.pg-oidc-validator.binary.sha256.linux-<arch>` and
`io.adguard.pg-oidc-validator.artifact.sha256.linux-<arch>`.

The `IMAGE-DIGESTS` release asset lists the index digest and the manifest
digest for each architecture. See [CNPG.md](../CNPG.md) for the cluster
configuration.

## Tested target images

The release pipeline validates the packaged archive in these images:

| Image | Digest | Userspace | PostgreSQL |
| --- | --- | --- | --- |
| `ghcr.io/cloudnative-pg/postgresql:18.7-standard-trixie` | `sha256:642f8994614f9cd395c59d29092d2c4b6e8d36694b27c76f16a3a5fecfb0343d` | Debian 13 | 18.7 |

Other CloudNativePG 18 variants (`minimal`, `system`, `trixie`) are not
tested. Do not claim support for them before running the validation job
against them.

## PostgreSQL versions

The OAuth validator API first appeared in PostgreSQL 18. The project does not
support earlier majors. The build matrix currently contains PostgreSQL 18
only.

## Limitations

- The archive targets glibc 2.38 or newer and OpenSSL 3. It does not run on
  musl-based distributions or on OpenSSL 1.1 systems.
- The archive requires a libcurl built with OpenSSL. A libcurl built with a
  different TLS backend does not provide `CURL_OPENSSL_4`.
- The archive contains one architecture. The `arm64` and `amd64` archives
  are not interchangeable.
