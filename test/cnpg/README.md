# CloudNativePG container test

This directory validates the OCI extension image inside the pinned
CloudNativePG PostgreSQL image. The test mounts the image filesystem
read-only at `/extensions/oidc-validator`, which is the layout that
Kubernetes ImageVolume provides. The validator is not copied into the
PostgreSQL library directory.

## Files

| File | Purpose |
| --- | --- |
| `in-container-extension.sh` | Runs inside the CloudNativePG image as the `postgres` user |
| `run-extension-image.sh` | Host driver: checks the image, extracts it, and starts the container |
| `make-tokens.sh` | Mints the tokens and writes `tokens.env` |

`test/k8s` runs the CloudNativePG ImageVolume test on a real cluster.

## What `run-extension-image.sh` checks

The driver checks the image before it starts PostgreSQL:

- the platform is the requested architecture;
- the image has no entrypoint and no command;
- the image user is `65532:65532`;
- the OCI labels contain the version, the source commit, and the
  PostgreSQL major version;
- the filesystem has only `lib`, `system`, `licenses`, `LICENSE` and
  `BUILD-INFO.json`;
- no file in the image is executable;
- `lib/pg_oidc_validator.so` is byte-identical to the release archive.

It then mounts the filesystem read-only and runs these checks:

- the module is absent from `pg_config --pkglibdir`;
- the module and the metadata are readable by the non-root user;
- the volume is read-only;
- the image has no extension control directory;
- every runtime library resolves, and the additional libraries come from
  the image;
- PostgreSQL starts with `shared_preload_libraries` and
  `oauth_validator_libraries`;
- `pg_get_loaded_modules()` reports the release version;
- `dynamic_library_path` contains the mounted library directory;
- TLS authentication works;
- native identity mapping maps the `email` claim to the database role;
- a second issuer authenticates;
- an EC key authenticates;
- non-TLS authentication works;
- empty scope opt-out works;
- requesting an unauthorized role is rejected;
- a non-TLS connection is rejected where only `hostssl` is configured.

The test adds the throwaway CA of the mock provider to a copy of the system
trust bundle and bind-mounts the copy over `/etc/ssl/certs/ca-certificates.crt`.
The PostgreSQL image itself is not modified.

## Reproduce locally

The job needs a Linux Docker host, because the container and the mock
provider share the host network namespace. On Docker Desktop for macOS,
start the provider in a container on the host network.

Build the image, then run the test:

```sh
version=1.1.0-adg.1
arch=amd64
work=$PWD/test-work

ci/package-extension.sh \
  --artifact "dist/pg_oidc_validator-v${version}-pg18-linux-${arch}.tar.gz" \
  --version "$version" --pg-major 18 --arch "$arch" \
  --cnpg-image "$(ci/cnpg-image.sh standard-bookworm image)" \
  --distribution bookworm --builder-image pg-oidc-builder:pg18 \
  --out dist/extension

docker buildx build --load --platform "linux/$arch" \
  --build-arg VERSION="$version" \
  --build-arg TARGETARCH="$arch" \
  --build-arg REVISION="$(git rev-parse HEAD)" \
  --build-arg CNPG_IMAGE="$(ci/cnpg-image.sh standard-bookworm image)" \
  -f ci/extension.Dockerfile \
  -t pg-oidc-extension:test dist/extension

mkdir -p "$work"
test/integration/start-mock.sh "$work"
test/cnpg/make-tokens.sh "$work" "$work/tokens.env" "$version"
cp dist/oauth_conn_test test/cnpg/in-container-extension.sh "$work/"
chmod +x "$work/oauth_conn_test" "$work/in-container-extension.sh"

test/cnpg/run-extension-image.sh \
  --image pg-oidc-extension:test \
  --cnpg-image "$(ci/cnpg-image.sh standard-bookworm image)" \
  --work "$work" \
  --version "$version" \
  --artifact "dist/pg_oidc_validator-v${version}-pg18-linux-${arch}.tar.gz" \
  --arch "$arch"
```
