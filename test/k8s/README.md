# CloudNativePG ImageVolume test

This suite proves the acceptance criterion of the extension image: a standard,
unmodified CloudNativePG PostgreSQL 18 image loads the validator only through
`spec.postgresql.extensions`.

It creates a kind cluster with Kubernetes 1.35 and containerd 2.3, installs
CloudNativePG, and creates a `Cluster` that references the extension image.
Kubernetes mounts the image as an `ImageVolume` at
`/extensions/oidc-validator`. The test then authenticates with synthetic JWTs.

`test/cnpg` runs the same authentication suite against a read-only mount of
the image. This suite adds the real Kubernetes and CloudNativePG code path.

## Requirements

| Component | Version |
| --- | --- |
| Kubernetes | 1.35 or newer, `ImageVolume` enabled by default |
| containerd | 2.1.0 or newer |
| CloudNativePG | 1.27 or newer, tested with 1.30.2 |
| tools | `docker`, `kind`, `kubectl`, `jq`, `base64` |

The versions are pinned in `ci/cnpg-test.env` and `ci/cnpg-images.env`.
`ci/cnpg-test.env` also pins the node image.

## Files

| File | Purpose |
| --- | --- |
| `kind-config.yaml` | Single-node kind cluster with the pinned node image |
| `mock-oidc.Dockerfile` | Test-only image for the in-cluster OIDC provider |
| `mock-oidc.yaml` | Deployment and Service for the provider |
| `cluster.yaml` | Template for the CloudNativePG `Cluster` |
| `run.sh` | Orchestrates the cluster, the deployment, and the checks |

## Run

```sh
test/k8s/run.sh \
  --artifact dist/pg_oidc_validator-v1.1.0-adg.1-pg18-linux-amd64.tar.gz \
  --oauth-client dist/oauth_conn_test \
  --version 1.1.0-adg.1 \
  --extension-image pg-oidc-extension:e2e
```

Build `pg-oidc-extension:e2e` first, or load the image of a previous run:

```sh
docker load -i dist/extension-image-linux-amd64.tar
docker tag pg-oidc-extension:test pg-oidc-extension:e2e
```

Pass `--keep` to keep the cluster after a failed run.

## What the test checks

- The `Cluster` becomes healthy with the extension configured.
- The mounted module is byte-identical to the release archive.
- The module is not installed in the PostgreSQL library directory.
- The image volume is mounted read-only.
- `dynamic_library_path` contains `/extensions/oidc-validator/lib`.
- `extension_control_path` stays `$system`, because the image has no `share`
  directory.
- `oauth_validator_libraries` names `pg_oidc_validator`.
- OAuth authentication succeeds without PostgreSQL TLS.
- OAuth authentication succeeds with PostgreSQL TLS.
- Native identity mapping maps the `email` claim to the database role.
- A request for an unauthorized role is rejected.

## Test-only details

The mock provider serves plain HTTP inside the cluster. The `Cluster` sets
`pg_oidc_validator.discovery_url_override` to the in-cluster URL, and the
synthetic tokens use `https://oidc.test/a` as the issuer. The validator still
validates the `iss` claim against the `pg_hba` issuer. This keeps the test
independent of a public certificate authority.

The container test in `test/cnpg` covers HTTPS discovery with a custom CA.

The test injects nothing into the PostgreSQL image. It does not copy the
module into `pkglibdir`, does not use an init container, and does not change
the CloudNativePG operator.

## Limitations

- The suite runs on `amd64` only. The ImageVolume mechanism does not depend
  on the CPU architecture, and the `arm64` image passes the container test.
- The cluster is not suitable for performance tests. It is a single node.
- A full cross-cluster test with PgBouncer, projected ServiceAccount tokens,
  and `ebala` runs separately.
