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
| `build.distribution` | Build userspace, for example `debian-12-bookworm` |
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
- `v1.2.0-adg.1` starts from upstream 1.2.0.

This format sorts after the upstream tag and cannot collide with an upstream
release.

The version reported by `pg_get_loaded_modules()` is the same downstream
version string.

## Tested target images

The release pipeline validates the packaged archive in these images:

| Image | Digest | Userspace | PostgreSQL |
| --- | --- | --- | --- |
| `ghcr.io/cloudnative-pg/postgresql:18.7-standard-bookworm` | `sha256:16127a86b16cfb45269aec7c1be34e4d29d347ef505745941aabb2767879b25a` | Debian 12 | 18.7 |

Other CloudNativePG 18 variants (`minimal`, `system`, `trixie`) are not
tested. Do not claim support for them before running the validation job
against them.

## PostgreSQL versions

The OAuth validator API first appeared in PostgreSQL 18. The project does not
support earlier majors. The build matrix currently contains PostgreSQL 18
only.

## Limitations

- The archive targets glibc 2.32 or newer and OpenSSL 3. It does not run on
  musl-based distributions or on OpenSSL 1.1 systems.
- The archive requires a libcurl built with OpenSSL. A libcurl built with a
  different TLS backend does not provide `CURL_OPENSSL_4`.
- The archive contains one architecture. The `arm64` and `amd64` archives
  are not interchangeable.
