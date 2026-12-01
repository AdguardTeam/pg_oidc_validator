# CloudNativePG example

This directory contains an example manifest for PostgreSQL 18 managed by
CloudNativePG. It accepts Kubernetes projected ServiceAccount tokens from more
than one cluster and loads the validator from the OCI extension image, with the
unmodified CloudNativePG PostgreSQL image. For the full settings, see the
[configuration reference](../../docs/reference/configuration.md).

## Files

| File | Purpose |
| --- | --- |
| `cluster.yaml` | A `Cluster` resource with the extension image, module settings and roles. |
| `pg_hba.conf` | Authentication rules used by the example. |
| `pg_ident.conf` | Identity map used by the example. |

## Image

The manifest uses the official CloudNativePG PostgreSQL image and mounts
`ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v1.1.0-adg.1` as an
ImageVolume:

```yaml
postgresql:
  extensions:
    - name: oidc-validator
      image:
        reference: ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v1.1.0-adg.1
      ld_library_path:
        - system
```

CloudNativePG adds `/extensions/oidc-validator/lib` to
`dynamic_library_path`. The image ships `libcurl.so.4` in `system/`, so
`ld_library_path` is required. See [CNPG.md](../../docs/CNPG.md) for the
supported tags, Kubernetes requirements, and the upgrade and rollback
procedure.

Do not build a custom PostgreSQL image. The extension image contains only the
validator and its runtime libraries.

## Apply the manifest

1. Replace the extension image tag, the issuer URLs, the JWKS URLs and the
   audiences in `cluster.yaml`.
2. Create the objects:

   ```bash
   kubectl apply -f examples/cloudnativepg/cluster.yaml
   ```

3. Wait for the cluster to become ready:

   ```bash
   kubectl get cluster workloads -w
   ```

## Configuration mechanisms

The example uses these CloudNativePG mechanisms:

| Mechanism | Use |
| --- | --- |
| `spec.postgresql.extensions` | The OCI extension image that contains the module. |
| `spec.postgresql.parameters` | `oauth_validator_libraries` and every `pg_oidc_validator.*` setting. Values are strings, which matches the single-line JSON configuration. |
| `spec.postgresql.pg_hba` | The `oauth` rules, in order. |
| `spec.managed.roles` | The login roles that workloads map to. |
| `spec.postgresql.parameters` with a projected volume | Use a `file://` JWKS URL when the database cluster cannot reach the Kubernetes API. |

`pg_ident.conf` has no dedicated field in the `Cluster` resource. The example
includes the file and assumes that the deployment already distributes
configuration files into the data directory, for example through an entry in
`spec.postgresql.parameters` (`include`, `hba_file`, or a mounted secret that is
copied at start). Add the map with the mechanism that your deployment uses.

The module does not need `shared_preload_libraries`, does not write to the data
directory, and needs no privileged operation, so it runs with the non-root user
of the CloudNativePG image.
