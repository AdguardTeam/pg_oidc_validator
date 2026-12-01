# Upstream synchronization

This repository is a downstream fork of
[percona/pg_oidc_validator](https://github.com/percona/pg_oidc_validator).
The relationship between our releases and the upstream revision is recorded
in `ci/upstream.env` and copied into every archive.

## Current base

| Field | Value |
| --- | --- |
| Upstream repository | `https://github.com/percona/pg_oidc_validator` |
| Upstream version | `1.1.0` |
| Upstream base revision | `ba9c4cb2dc9bd2e9779c7a33f7a30c9bb8c97862` |

The release workflow rejects a tag whose base version differs from
`UPSTREAM_VERSION`.

## Downstream delta

Keep functional changes and release infrastructure in separate commits. This
makes an upstream contribution possible without carrying AdGuard-specific
files.

### Upstreamable changes

- The HTTP cache removes an expired entry after it releases the dshash
  partition lock. The previous code deadlocked the backend on expiry.
- The HTTP header callback keeps a parsed `Cache-Control: max-age` value
  instead of clearing it on the next header line.
- The build links `-lssl -lcrypto` explicitly, so the module declares its
  OpenSSL dependency.
- The module version comes from the `PG_OIDC_VALIDATOR_VERSION` build
  define, with the previous version as the default.
- The linker version script limits the exported symbols to the three entry
  points PostgreSQL uses.
- Unit tests for JWKS key selection, scope parsing, and issuer helpers.

### Downstream-only changes

- GitHub Actions workflows for CI, releases, and artifact validation.
- Build and packaging scripts under `ci/`.
- Release artifact metadata and provenance.
- The CloudNativePG image example and the release documentation.
- The `-adg.<revision>` version suffix.

## Update the upstream base

1. Fetch the upstream repository and inspect the new commits:

   ```sh
   git remote add upstream https://github.com/percona/pg_oidc_validator
   git fetch upstream --tags
   git log --oneline HEAD..upstream/main
   ```

2. Merge the upstream tag or commit into the downstream main branch:

   ```sh
   git merge v1.2.0
   ```

3. Resolve conflicts in favour of the upstream code, then re-apply the
   downstream fixes that the merge removed. The cache fixes and the version
   define are the most likely conflicts.

4. Update `ci/upstream.env` in the same commit:

   ```sh
   git rev-parse v1.2.0^{commit}
   ```

   Set `UPSTREAM_VERSION` and `UPSTREAM_BASE_REVISION` to the new values.
   Update `UPSTREAM_REPOSITORY` only if the upstream repository moved.

5. Run the full CI pipeline. The unit tests and the integration suite must
   pass.
6. Publish the next downstream release. The first release on a new upstream
   base resets the revision to `-adg.1`.

## Contribute a fix upstream

1. Create a branch from the upstream base revision.
2. Cherry-pick only the upstreamable commits. Do not include `ci/`,
   `.github/workflows/`, `docs/`, `docker/`, or release-only changes.
3. Remove wording that mentions AdGuard, downstream versions, or release
   artifacts.
4. Run the upstream build and test commands from `README.md`.
5. Open the pull request against the upstream repository.

## Version rules

- A downstream version is `<upstream-base>-adg.<revision>`.
- The first downstream release on a new upstream base uses revision `1`.
- Every later change, including a rebuild against a new PostgreSQL minor,
  increments the revision.
- Tags are never moved and release assets are never replaced.

See [RELEASING.md](RELEASING.md) for the release procedure and
[reference/ARTIFACTS.md](reference/ARTIFACTS.md) for the artifact format.
