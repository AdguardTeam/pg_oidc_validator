# pg_oidc_validator in a CloudNativePG image

`docker/cnpg/Dockerfile` adds a released `pg_oidc_validator` archive to a
CloudNativePG PostgreSQL image. The image does not compile the module and
does not download anything when PostgreSQL starts.

## Tested image

| Field | Value |
| --- | --- |
| Image | `ghcr.io/cloudnative-pg/postgresql:18.7-standard-bookworm` |
| Digest | `sha256:16127a86b16cfb45269aec7c1be34e4d29d347ef505745941aabb2767879b25a` |
| Userspace | Debian 12 bookworm, glibc 2.36 |
| PostgreSQL | 18.7 |
| Library directory | `/usr/lib/postgresql/18/lib` |
| Runtime user | `postgres`, uid 26 |

The CI pipeline builds this image and runs the authentication tests inside
it. Other CloudNativePG tags (`minimal`, `system`, `trixie`) are not tested.
Add a matrix row in `.github/workflows/_validate-artifacts.yml` after a
successful run against another image.

## Build the image

```sh
docker build \
  --build-arg VALIDATOR_VERSION=1.1.0-adg.1 \
  --build-arg TARGETARCH=amd64 \
  -f docker/cnpg/Dockerfile \
  -t registry.example.com/pg-oidc:18.7 .
```

`TARGETARCH` selects the archive. Use `amd64` for x86 nodes and `arm64` for
ARM nodes. Build on the same architecture as the target nodes, or use
BuildKit cross-platform build support.

The Dockerfile:

1. starts from the pinned CloudNativePG image;
2. installs `ca-certificates` and `libcurl4`;
3. downloads the pinned archive and `SHA256SUMS` from the GitHub Release;
4. verifies the checksum;
5. installs `lib/pg_oidc_validator.so` into `pg_config --pkglibdir`;
6. removes the download tool and package lists;
7. returns to the non-root `postgres` user and leaves the image entrypoint
   and command unchanged.

The base image does not contain `libcurl4`. It also has no `ENTRYPOINT`; the
CloudNativePG operator starts the `postgres` process directly.

To pin the archive hash as well as the version:

```sh
docker build \
  --build-arg VALIDATOR_VERSION=1.1.0-adg.1 \
  --build-arg TARGETARCH=amd64 \
  --build-arg VALIDATOR_ARCHIVE_SHA256=<sha256> \
  -f docker/cnpg/Dockerfile \
  -t registry.example.com/pg-oidc:18.7 .
```

## Private repository

Pass a token as a BuildKit secret. The Dockerfile reads it only in the
download step and never writes it to an image layer.

```sh
printf '%s' "$GITHUB_TOKEN" >/tmp/pg-oidc-token
docker build \
  --secret id=github_token,src=/tmp/pg-oidc-token \
  --build-arg VALIDATOR_VERSION=1.1.0-adg.1 \
  --build-arg TARGETARCH=amd64 \
  -f docker/cnpg/Dockerfile \
  -t registry.example.com/pg-oidc:18.7 .
rm -f /tmp/pg-oidc-token
```

The token needs permission to read the release assets (`contents: read` on
the repository). Never add the token as a build argument.

## Configure the cluster

The module is a shared library. Enable it in `postgresql.conf` and add an
`oauth` rule to `pg_hba.conf`. A CloudNativePG `Cluster` can set both:

```yaml
apiVersion: postgresql.cnpg.io/v1
kind: Cluster
metadata:
  name: pg-oidc
spec:
  instances: 3
  imageName: registry.example.com/pg-oidc:18.7
  postgresql:
    parameters:
      oauth_validator_libraries: pg_oidc_validator
      pg_oidc_validator.authn_field: email
    pg_hba:
      - hostssl all all 0.0.0.0/0 oauth scope="pgscope",issuer=https://issuer.example,map=oidc
    pg_ident:
      - oidc alice@example.com alice
```

Check the CloudNativePG version for `postgresql.pg_hba` and
`postgresql.pg_ident` support. The operator restarts PostgreSQL when these
settings change.

## Certificate trust

The module uses the system CA store for the OIDC provider. Public providers
work without changes. To use a private CA, add it in a derived image:

```dockerfile
FROM registry.example.com/pg-oidc:18.7
USER root
COPY private-ca.crt /usr/local/share/ca-certificates/private-ca.crt
RUN update-ca-certificates
USER postgres
```

Do not disable TLS verification.

## Upgrade the module

1. Publish a new validator release.
2. Rebuild the image with the new `VALIDATOR_VERSION`.
3. Update `spec.imageName` to the new image tag or digest.
4. Let CloudNativePG perform the rolling restart.

The image contains the module at build time. No pod downloads it at
startup, and no init container is required.

## Verify an image

```sh
docker run --rm --entrypoint bash registry.example.com/pg-oidc:18.7 -c \
  'ls -l "$(pg_config --pkglibdir)/pg_oidc_validator.so"'

docker run --rm --entrypoint bash registry.example.com/pg-oidc:18.7 -c \
  'grep -c pg_oidc_validator "$(pg_config --pkglibdir)/pg_oidc_validator.so"'
```

The full check starts PostgreSQL and authenticates a token. See
`test/cnpg/README.md`.
