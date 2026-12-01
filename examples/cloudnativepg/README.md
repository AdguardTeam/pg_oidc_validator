# CloudNativePG example

This directory contains an example image and manifest for PostgreSQL 18 managed
by CloudNativePG. It accepts Kubernetes projected ServiceAccount tokens from
more than one cluster. For the full settings, see the
[configuration reference](../../docs/reference/configuration.md).

## Files

| File | Purpose |
| --- | --- |
| `Dockerfile` | Adds the module to the CloudNativePG PostgreSQL 18 image. |
| `cluster.yaml` | A `Cluster` resource with the module settings and roles. |
| `pg_hba.conf` | Authentication rules used by the example. |
| `pg_ident.conf` | Identity map used by the example. |

## Build the image

Run these commands from the repository root:

```bash
docker build -t registry.example.com/postgres-oidc:18 \
  -f examples/cloudnativepg/Dockerfile .
docker push registry.example.com/postgres-oidc:18
```

The build uses the same PostgreSQL 18 packages as the CloudNativePG image, so
the module matches the server ABI. The runtime stage installs `libcurl4`, the
only shared library that the module needs.

## Apply the manifest

1. Replace the image name, the issuer URLs, the JWKS URLs and the audiences in
   `cluster.yaml`.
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
| `spec.imageName` | The image that contains the module. |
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
