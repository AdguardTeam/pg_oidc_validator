# Continuous integration

The pipeline has one required goal: prove that the packaged archive loads and
authenticates in the intended PostgreSQL runtime. Compilation alone is not a
passing result.

## Workflows

| Workflow | Trigger | Purpose |
| --- | --- | --- |
| `ci.yml` | Pull request, push to `main`, manual | Format, build, unit tests, sanitizers, artifact validation |
| `release.yml` | Tag `v*-adg.*`, manual dry run | Build, validate, and publish a GitHub Release |
| `upstream-build.yml` | Pull request with source changes | PostgreSQL contrib Make and Meson builds, clang-tidy |
| `upstream-e2e.yml` | Pull request, push to `main` | Upstream Keycloak device-flow RSpec suite |
| `rpm-build.yml` | Pull request with source or RPM changes | RPM packaging build |
| `format-check.yml` | Pull request, push | clang-format 20 check |

`ci.yml` calls two reusable workflows:

- `_build-binaries.yml` contains the build and packaging matrix.
- `_validate-artifacts.yml` contains the integration and CNPG image matrix.

The release workflow calls the same two workflows. A release candidate and a
branch build therefore use the same environment and the same tests.

## Build matrix

| PostgreSQL | Architecture | Runner | Build userspace |
| --- | --- | --- | --- |
| 18 | `amd64` | `ubuntu-24.04` | Debian 12 bookworm container |
| 18 | `arm64` | `ubuntu-24.04-arm` | Debian 12 bookworm container |

The runner architecture and the artifact architecture are the same. The
build runs inside the pinned `debian:bookworm` image from
`ci/builder.Dockerfile`, not on the Ubuntu runner userspace. This keeps the
glibc symbol floor at the CloudNativePG bookworm baseline.

To add a PostgreSQL major, add rows to the matrix in
`_build-binaries.yml` and `_validate-artifacts.yml`. The artifact name
includes the major.

## Validation matrix

For each PostgreSQL major and architecture, `_validate-artifacts.yml` runs
the native integration suite. The packaged archive is installed into a
PostgreSQL 18 server on the runner, and `test/integration/artifact.sh`
runs against that server.

`_build-extension-images.yml` then builds the CloudNativePG extension image
from the same archive and runs two suites:

1. **Container test.** `test/cnpg/run-extension-image.sh` mounts the image
   filesystem read-only at `/extensions/oidc-validator` inside the pinned
   CloudNativePG image and runs the OAuth suite.
2. **Kubernetes test.** `test/k8s/run.sh` creates a kind cluster with
   Kubernetes 1.35, installs CloudNativePG, and uses the real
   `spec.postgresql.extensions` stanza with the unmodified official
   PostgreSQL image.

Both suites run for the pinned image in `ci/cnpg-images.env`. They do not
claim support for other CloudNativePG variants.

## Job details

| Job | What it proves |
| --- | --- |
| `format` | Sources match `.clang-format` |
| `build` | The module compiles, packages, and passes the ELF gate for both architectures |
| `unit` | JWKS key selection, scopes, Azure scope matching, issuer URL handling |
| `sanitizers` | Unit tests pass under AddressSanitizer and the full integration suite passes under UndefinedBehaviorSanitizer |
| `validate / integration` | The packaged archive authenticates in a native PostgreSQL 18 server |
| `extension-images / extension-image` | The OCI extension image has the expected layout, runtime libraries, and OAuth behavior inside the pinned CNPG image |
| `extension-images / kubernetes` | CloudNativePG mounts the image as an ImageVolume and PostgreSQL authenticates through it |
| `upstream-build` | The upstream contrib Make and Meson builds still work. clang-tidy reports findings without blocking, because the upstream tree has existing style findings. |
| `upstream-e2e` | The upstream Keycloak device-flow test still works with a browser |
| `rpm-build` | The RPM packaging still builds |

The native integration suite covers:

- JWT signature, issuer, expiry, and claim checks;
- RSA and EC key selection by `kid`;
- `scope` and `scp` claims and empty-scope opt-out;
- multi-issuer authentication;
- native PostgreSQL identity mapping through `pg_ident.conf`;
- rejection of an unauthorized role selection;
- JWKS caching and key rotation;
- TLS and non-TLS database connections.

## Runner policy and limitations

- The pipeline uses native GitHub-hosted runners. It does not use QEMU or
  cross-compilation. An `arm64` artifact is built and tested on an `arm64`
  runner.
- If the `ubuntu-24.04-arm` runner is not available to the repository, the
  arm64 jobs fail. Do not replace them with an emulated build and call the
  architecture tested.
- Sanitizers run on `amd64` only. AddressSanitizer instruments the unit
  test binary. The server module runs under UndefinedBehaviorSanitizer in
  the full integration suite. AddressSanitizer is not applied to the
  PostgreSQL server process: preloading its runtime deadlocks server
  startup in the test environment. UndefinedBehaviorSanitizer reports
  integer, alignment, bounds, and lifetime errors without a preload.
- The CNPG jobs need Docker with host networking on the runner. They start a
  mock OIDC provider on `127.0.0.1` and let the container reach it.
- The browser-based upstream suite uses the Chrome installation from the
  GitHub runner image and the pinned `quay.io/keycloak/keycloak:26.8.2`
  image. Keycloak 26.8 changed the device-code and submit control markup,
  and `test/keycloak_device_flow.rb` accepts both old and new selectors.
- Only the pinned CloudNativePG image digest is tested. Add a new matrix row
  after a successful run against another image.

## Caching

The builder image is cached with the GitHub Actions Docker cache
(`type=gha`). The package installation layers dominate the build time. The
compiled module is small and is rebuilt on every run.

## Required status checks

Configure branch protection with the checks that GitHub actually reports.
Reusable workflows called with `uses:` do not create a check of their own;
GitHub reports the child jobs:

- `Format` and `Formatting Check`
- `Build binaries / Build pg18 linux/amd64`
- `Build binaries / Build pg18 linux/arm64`
- `Unit tests` (both workflows)
- `Sanitizers`
- `Validate artifacts / Integration linux/amd64`
- `Validate artifacts / Integration linux/arm64`
- `Build extension images / Extension image linux/amd64`
- `Build extension images / Extension image linux/arm64`
- `Build extension images / Kubernetes ImageVolume linux/amd64`
- `PostgreSQL 18 integration`

The RPM and upstream build workflows provide extra coverage and can be
required after they have a stable history. The Oracle Linux 9 RPM job is
marked experimental: a failure does not fail the workflow run, but the job
check is still reported as failed.

## Reproduce a build locally

```sh
docker build --build-arg PG_MAJOR=18 -f ci/builder.Dockerfile \
  -t pg-oidc-builder:18 .

VERSION=1.1.0-adg.1
ARCH=$(uname -m | sed 's/x86_64/amd64/; s/aarch64/arm64/')
mkdir -p dist
docker run --rm -v "$PWD:/src" -v "$PWD/dist:/out" \
  -e VERSION -e OUT_DIR=/out -e TARGET_ARCH="$ARCH" -e PG_MAJOR=18 \
  -e BUILD_IMAGE=debian:bookworm \
  pg-oidc-builder:18 /src/ci/build.sh

ci/verify-artifact.sh \
  --artifact "dist/pg_oidc_validator-v${VERSION}-pg18-linux-${ARCH}.tar.gz" \
  --version "$VERSION" --pg-major 18 --arch "$ARCH"
```

See `test/integration/README.md` and `test/cnpg/README.md` for the test
suites.
