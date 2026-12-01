# Release a version

This guide describes how to publish a reviewed, validated release. The
process uses a Git tag, GitHub Actions, and a protected `release`
environment.

## Prerequisites

- The `release` environment exists in the repository settings and has at
  least one required reviewer. Restrict it to tags that match `v*-adg.*`.
- The repository variable `RELEASE_PUBLISH_ENABLED` is `true`. Publish the
  first release only after review and after an explicit approval decision.
  Until the variable is set, a tag builds and validates but does not
  publish.
- The repository allows GitHub Actions to create releases with the
  `GITHUB_TOKEN`. No personal access token is required.
- The publish job has `packages: write`, so the `GITHUB_TOKEN` can push to
  `ghcr.io/adguardteam/pg_oidc_validator`. No personal access token is
  required.
- Set the container package visibility after the first release if consumers
  must pull it without authentication.
- The source tree is on the commit that will be tagged, and the working tree
  is clean.

## 1. Prepare the version

1. Move the entries under `## [Unreleased]` in `CHANGELOG.md` to a new
   section named `## [<version>] - <date>`.
2. Leave an empty `## [Unreleased]` section above it.
3. If the release changes the upstream base, update `ci/upstream.env` as
   described in [UPSTREAM.md](UPSTREAM.md).
4. Open a pull request, obtain review, and merge it.

The version must use the form `<upstream-base>-adg.<revision>`. The release
workflow rejects other forms.

## 2. Create the tag

Create an annotated tag on the merged commit and push it:

```sh
git tag -a v1.1.0-adg.1 -m "pg_oidc_validator 1.1.0-adg.1"
git push origin v1.1.0-adg.1
```

The tag push starts `.github/workflows/release.yml`. The workflow checks out
the commit that preflight verified for every build and publish job, and the
publish job refuses to continue if the tag has moved to another commit. The
workflow:

1. checks the tag form, the changelog section, the upstream base, and that
   no release exists for the tag;
2. builds and packages the archives for PostgreSQL 18 on `amd64` and
   `arm64`;
3. verifies each archive;
4. runs the integration suite against each packaged archive;
5. builds the CloudNativePG extension image for each archive and runs the
   authentication tests against a read-only mount of the image;
6. runs the Kubernetes ImageVolume test with CloudNativePG;
7. waits for approval of the `release` environment;
8. builds and pushes the multi-architecture extension image to
   `ghcr.io/adguardteam/pg_oidc_validator`, records the image digests in the
   `IMAGE-DIGESTS` asset, and verifies that the published module is
   byte-identical to the release archive;
9. generates `SHA256SUMS`, creates build provenance attestations, renders
   release notes, and creates the GitHub Release with all assets.

A failed build or test stops the pipeline. The publish job does not start.

## 3. Approve the publish job

Open the workflow run and approve the `Publish GitHub Release` job. The job
creates the release and prints its URL.

The approval is a mandatory gate for the first stable release and for every
later release. The repository setting is the source of truth: if the
environment has no required reviewers, add them before pushing the tag.

## 4. Verify the release

```sh
version=1.1.0-adg.1
gh release download "v${version}" --repo AdguardTeam/pg_oidc_validator
sha256sum -c SHA256SUMS
gh attestation verify \
  "pg_oidc_validator-v${version}-pg18-linux-amd64.tar.gz" \
  --repo AdguardTeam/pg_oidc_validator
```

Then check the extension image and its digests:

```sh
version=1.1.0-adg.1
gh release download "v${version}" --repo AdguardTeam/pg_oidc_validator \
  --pattern IMAGE-DIGESTS
cat IMAGE-DIGESTS
docker buildx imagetools inspect \
  "ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v${version}"
```

The image must contain two manifests, `linux/amd64` and `linux/arm64`. Run
the checks in [test/k8s/README.md](../test/k8s/README.md) against the
published image before you announce the release.

## Dry run

To build and validate a tag without publishing:

```sh
gh workflow run release.yml --repo AdguardTeam/pg_oidc_validator \
  --ref v1.1.0-adg.1 -f tag=v1.1.0-adg.1 -f dry_run=true
```

`--ref` must name the tag. The preflight job rejects a manual run whose ref
commit is not the tag commit, so a dry run cannot build another commit under
a release tag.

The dry run uses the same build and validation jobs. The publish job is
skipped.

## Rebuild for a new PostgreSQL minor release

A PostgreSQL minor release can change the build headers and the server
binary. Publish a new downstream revision:

1. Confirm the new minor exists in the PGDG repository.
2. Re-run CI. The builder image installs the current
   `postgresql-server-dev-18`.
3. Create the tag `v<same-base>-adg.<next>`, for example `v1.1.0-adg.2`.
4. Approve the publish job after all validation jobs pass.
5. Update the tested image digest in
   [reference/ARTIFACTS.md](reference/ARTIFACTS.md) if the target
   CloudNativePG tag changed.

Do not reuse a tag and do not replace published assets. A published release
is immutable.

## Failed release

- If the workflow failed before creating the release, fix the cause and use
  a new downstream revision. You may delete an unpublished tag only if no
  release exists and no asset was ever published.
- If the workflow pushed an image but failed before it created the release,
  do not overwrite the image tag. Use a new downstream revision. A failed
  image push cannot be rolled back; the tag stays immutable.
- If the release exists with incomplete assets, do not overwrite it. Create
  a new downstream revision and publish that.
- If the publish job failed after approval but before `gh release create`,
  re-run the failed job. The preflight check still rejects an existing
  release.

## Adding a PostgreSQL major version

1. Confirm the major exposes the OAuth validator API.
2. Add matrix entries for the major and both architectures in
   `.github/workflows/_build-binaries.yml` and
   `.github/workflows/_validate-artifacts.yml`.
3. Add a CloudNativePG image for the major to the validation matrix.
4. Add release archives for the major to the same release only if the
   changelog records the new support.
5. Update the image tags and the compatibility matrix in [CNPG.md](CNPG.md).
6. Update [reference/ARTIFACTS.md](reference/ARTIFACTS.md).

## When ABI compatibility must be revalidated

Run the full release pipeline when any of these change:

- the PostgreSQL major or minor version;
- the compiler, glibc, libcurl, or OpenSSL used by the builder image;
- the target CloudNativePG image;
- source code that changes exported symbols or the OAuth validator callbacks.

The pipeline validates the packaged archive in the target image. A successful
compile is not evidence of ABI compatibility.
