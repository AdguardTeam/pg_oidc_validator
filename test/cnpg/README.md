# CNPG image validation

This directory validates a packaged release archive inside the pinned
CloudNativePG PostgreSQL image. The test starts PostgreSQL in the image, loads
the installed module, and authenticates with tokens minted on the host.

## Files

| File | Purpose |
| --- | --- |
| `Dockerfile.test` | Test-only overlay that trusts the mock provider CA |
| `make-tokens.sh` | Mints the tokens and writes `tokens.env` |
| `run-in-container.sh` | Runs inside the image as the `postgres` user |

The overlay starts from the image built by `docker/cnpg/Dockerfile` and adds
one CA certificate for the host mock provider. It does not change the module.

## CI flow

The `cnpg-image` job in `.github/workflows/_validate-artifacts.yml`:

1. downloads the packaged archive for the architecture;
2. starts the mock OIDC provider on the runner;
3. writes `tokens.env` with a token per test user;
4. serves the archive and `SHA256SUMS` over HTTP;
5. builds `docker/cnpg/Dockerfile` with that HTTP URL as
   `RELEASE_BASE_URL`;
6. builds `Dockerfile.test` on top;
7. runs `run-in-container.sh` in the final image.

This exercises the real download, checksum, extraction, and install steps.

## What `run-in-container.sh` proves

- The installed library finds every runtime shared library.
- PostgreSQL starts with `shared_preload_libraries` and
  `oauth_validator_libraries`.
- `pg_get_loaded_modules()` reports the release version.
- TLS authentication works.
- Native identity mapping maps the `email` claim to the database role.
- A second issuer authenticates.
- An EC key authenticates.
- Non-TLS authentication works.
- Empty scope opt-out works.
- Requesting an unauthorized role is rejected.
- A non-TLS connection is rejected where only a `hostssl` rule is
  configured.

The script exits non-zero if any check fails and prints the PostgreSQL log
tail.

## Reproduce locally

The job needs a Linux Docker host. The container and the mock provider share
the host network namespace, so the issuer URL uses `127.0.0.1`.

```sh
work=/tmp/cnpg-test
version=1.1.0-adg.1
arch=amd64

mkdir -p "$work/releases/download/v${version}"
test/integration/start-mock.sh "$work"
test/cnpg/make-tokens.sh "$work" "$work/tokens.env" "$version"
cp dist/*.tar.gz "$work/releases/download/v${version}/"
(cd "$work/releases/download/v${version}" && sha256sum ./*.tar.gz > SHA256SUMS)
cp dist/oauth_conn_test "$work/"
cp test/cnpg/run-in-container.sh "$work/"
chmod +x "$work/oauth_conn_test" "$work/run-in-container.sh"
chmod -R a+rX "$work"

python3 -m http.server 8080 --bind 127.0.0.1 --directory "$work/releases" &

docker build --network host \
  --build-arg VALIDATOR_VERSION="$version" \
  --build-arg TARGETARCH="$arch" \
  --build-arg RELEASE_BASE_URL="http://127.0.0.1:8080/releases/download" \
  -f docker/cnpg/Dockerfile -t pg-oidc-cnpg:test docker/cnpg

docker build --build-arg TEST_BASE_IMAGE=pg-oidc-cnpg:test \
  -f test/cnpg/Dockerfile.test -t pg-oidc-cnpg:validate "$work"

docker run --rm --network host -v "$work:/test:ro" \
  -e TOKENS_FILE=/test/tokens.env \
  -e OAUTH_CLIENT=/test/oauth_conn_test \
  --entrypoint /test/run-in-container.sh pg-oidc-cnpg:validate
```

On Docker Desktop for macOS, `--network host` does not share the macOS host
network. Use a Linux virtual machine or run the job in GitHub Actions.
