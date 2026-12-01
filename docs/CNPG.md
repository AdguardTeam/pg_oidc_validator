# CloudNativePG extension image

`pg_oidc_validator` is published as a small OCI image for the CloudNativePG
ImageVolume extension mechanism. The official CloudNativePG PostgreSQL image
stays unchanged. Kubernetes mounts the validator image read-only at
`/extensions/oidc-validator`, and PostgreSQL loads the validator from there.

The image is the preferred distribution for CloudNativePG deployments. The
GitHub Release archives stay available for other installations.

## Supported images

| Image | Contents |
| --- | --- |
| `ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v<version>` | Immutable release image |
| `ghcr.io/adguardteam/pg_oidc_validator:18-bookworm` | Rolling tag for the newest PostgreSQL 18 bookworm release |

Example for version `1.1.0-adg.1`:

```text
ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v1.1.0-adg.1
```

The tag names the PostgreSQL major version (`18`) and the Linux distribution
(`bookworm`). Do not use this image with another PostgreSQL major version or
another distribution.

Each release publishes a multi-architecture image index and an `IMAGE-DIGESTS`
asset in the GitHub Release. If the container package is private, add an
`imagePullSecrets` entry to the CloudNativePG service account. Pin the digest
for production:

```yaml
image:
  reference: ghcr.io/adguardteam/pg_oidc_validator@sha256:<index-digest>
```

`docker buildx imagetools inspect <reference>` shows the digest and the
per-architecture manifests.

## Compatibility

| Component | Requirement |
| --- | --- |
| PostgreSQL | 18 |
| Linux distribution | Debian 12 (bookworm) |
| CPU architecture | `amd64`, `arm64` |
| CloudNativePG | 1.27 or newer; tested with 1.30.2 |
| Kubernetes | 1.33 or newer with the `ImageVolume` feature gate; 1.35 and newer enable it by default, 1.36 makes it stable |
| Container runtime | containerd 2.1.0 or newer, or CRI-O 1.31 or newer |

CloudNativePG 1.27 introduced the `.spec.postgresql.extensions` stanza. Image
catalogs with extensions require CloudNativePG 1.29. CloudNativePG itself has
no feature gate for this feature. The Kubernetes `ImageVolume` gate and the
container runtime decide whether the image volume can be mounted.

### Image size

| Architecture | Compressed image | Unpacked filesystem |
| --- | --- | --- |
| `arm64` | about 0.9 MiB | about 2 MiB |
| `amd64` | about 0.9 MiB | about 2 MiB |

Most of the unpacked filesystem is third-party license text. The validator
binary is about 330 KiB.

## Image contents

```text
/
├── lib/
│   └── pg_oidc_validator.so
├── system/
│   ├── libcurl.so.4 -> libcurl.so.4.8.0
│   ├── libcurl.so.4.8.0
│   └── ... transitive libraries that the PostgreSQL image does not provide
├── licenses/
│   └── <debian-package>/copyright
├── LICENSE
└── BUILD-INFO.json
```

The image has no PostgreSQL binaries, no operating system, no shell, no
package manager, no compiler, no test binary, no entrypoint and no
configuration. The files are owned by root, have mode `0644` or `0755`, and
the image declares `USER 65532:65532`.

The mount is read-only and `noexec`, as Kubernetes requires for image volumes.
The dynamic loader maps the libraries without executing them, so `noexec` does
not affect the validator.

### Runtime libraries

The validator links `libcurl` for OIDC discovery and JWKS retrieval, and it
uses the OpenSSL 3 library that PostgreSQL already loads for TLS.

The CloudNativePG PostgreSQL image does not contain `libcurl4`. The extension
image therefore ships `libcurl.so.4` and the transitive libraries that the
target image does not provide:

| Library | Debian package |
| --- | --- |
| `libcurl.so.4` | `libcurl4` |
| `libnghttp2.so.14` | `libnghttp2-14` |
| `libpsl.so.5` | `libpsl5` |
| `libssh2.so.1` | `libssh2-1` |
| `librtmp.so.1` | `librtmp1` |
| `libbrotlidec.so.1` | `libbrotli1` |
| `libbrotlicommon.so.1` | `libbrotli1` |

The image does not bundle glibc, the dynamic loader, or OpenSSL. PostgreSQL
provides those libraries. The validator uses the `libcrypto.so.3` instance
that the server already loaded, so the process has one crypto library.

The library list is not a copy of `ldd`. `ci/collect-system-libs.sh` compares
the dependency closure with the libraries of the pinned CloudNativePG image
and copies only the missing entries. `BUILD-INFO.json` records the exact set,
its package versions, and the checksum of each file.

## Minimal Cluster configuration

```yaml
apiVersion: postgresql.cnpg.io/v1
kind: Cluster
metadata:
  name: pg-oidc
spec:
  instances: 3
  imageName: ghcr.io/cloudnative-pg/postgresql:18.7-standard-bookworm
  storage:
    size: 10Gi
  postgresql:
    extensions:
      - name: oidc-validator
        image:
          reference: ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v1.1.0-adg.1
          pullPolicy: IfNotPresent
        ld_library_path:
          - system
    parameters:
      oauth_validator_libraries: pg_oidc_validator
      pg_oidc_validator.authn_field: email
    pg_hba:
      - hostssl all alice 10.0.0.0/8 oauth scope="pgscope",issuer=https://issuer.example,map=map_a
    pg_ident:
      - map_a alice@example.com alice
```

`ld_library_path: [system]` is required because the image contains additional
runtime libraries. If a future image contains no additional library, omit the
field; the release notes state when this changes.

Do not add `CREATE EXTENSION`, an extension control file, or an SQL script.
The validator is an authentication module, not a SQL extension.

## How PostgreSQL loads the validator

CloudNativePG mounts the image at `/extensions/<name>` and generates the
server configuration automatically:

| Image directory | Server setting |
| --- | --- |
| `lib/` | `/extensions/<name>/lib` is appended to `dynamic_library_path` |
| `share/` | `/extensions/<name>/share` is appended to `extension_control_path` |
| `system/` | `/extensions/<name>/system` is appended to `LD_LIBRARY_PATH` when listed in `ld_library_path` |

The operator adds a default directory only if the directory exists in the
image. This image has `lib` and no `share`, so `dynamic_library_path` gets the
new entry and `extension_control_path` stays at `$system`.

`oauth_validator_libraries = pg_oidc_validator` uses the module name without a
path. PostgreSQL appends `.so`, searches `dynamic_library_path`, and loads the
library with `dlopen`. The module name must also match the `validator=`
argument in `pg_hba.conf` when the list contains more than one library. With a
single library the argument is optional.

This behavior is specific to OAuth validator modules. PostgreSQL resolves the
name through `dynamic_library_path`, and the validator does not need
`CREATE EXTENSION`. The `test/k8s` suite asserts this path on a real cluster.

## Kubernetes ImageVolume requirements

The image volume source needs these conditions:

1. Kubernetes 1.33 or newer.
2. The `ImageVolume` feature gate. Kubernetes 1.35 enables it by default. On
   1.33 and 1.34, enable it on the API server, the controller manager, the
   scheduler and the kubelet.
3. containerd 2.1.0 or newer, or CRI-O 1.31 or newer.
4. A CloudNativePG version with the `extensions` stanza, 1.27 or newer.

Verify that the API server accepts the volume source:

```sh
kubectl explain pod.spec.volumes.image
```

Verify the runtime version on the nodes:

```sh
kubectl get nodes -o wide
kubectl get node <node> -o jsonpath='{.status.nodeInfo.containerRuntimeVersion}'
```

If the gate is disabled, the pod stays in `ContainerCreating` and the event
mentions the invalid volume source. Confirm the Kubernetes version and the
runtime version before you change the cluster.

## Upgrade

1. Read the release notes and the `IMAGE-DIGESTS` asset.
2. Change `image.reference` to the new tag or digest.
3. Apply the manifest.

A new extension image changes the pod template. CloudNativePG performs a
rolling update and restarts the pods. PostgreSQL does not replace a loaded
library in a running server.

If the release changes `ld_library_path`, `bin_path` or `env`, restart the
cluster manually after the rollout:

```sh
kubectl cnpg restart <cluster>
```

CloudNativePG does not trigger that restart automatically.

## Rollback

1. Change `image.reference` back to the previous tag or digest.
2. Apply the manifest.
3. Apply the matching validator parameters from the previous release notes.
4. If the rollback changes `ld_library_path`, `bin_path` or `env`, run
   `kubectl cnpg restart <cluster>`.

Published tags are immutable. The previous image stays in the registry, so a
rollback needs no rebuild.

## Verify a release

Two suites test the image. Both use the unmodified CloudNativePG PostgreSQL
image.

`test/cnpg/run-extension-image.sh` mounts the image filesystem read-only at
`/extensions/oidc-validator` and runs the OAuth suite. It checks the layout,
the checksums, the runtime libraries, the read-only mount, non-root
readability, and authentication over TLS and without TLS.

`test/k8s/run.sh` creates a kind cluster with Kubernetes 1.35, installs
CloudNativePG, creates a `Cluster` with `spec.postgresql.extensions`, and
authenticates with synthetic tokens. This is the acceptance test for the
ImageVolume mechanism.

```sh
test/k8s/run.sh \
  --artifact dist/pg_oidc_validator-v1.1.0-adg.1-pg18-linux-amd64.tar.gz \
  --oauth-client dist/oauth_conn_test \
  --version 1.1.0-adg.1 \
  --extension-image pg-oidc-extension:e2e
```

The Kubernetes test runs on `amd64` only. The ImageVolume mechanism is the same
on `arm64`, and the `arm64` image passes the container test.

## Limitations

- Only PostgreSQL 18, Debian 12 (bookworm), `amd64` and `arm64` are supported.
  Do not use the image with another major version, distribution or
  architecture.
- The image does not replace a library in a running server. Every extension
  change restarts the pods.
- The provider certificate must be trusted by the PostgreSQL image. The
  extension image does not add a CA bundle, because that would be
  environment-specific configuration. Use the system trust store of the
  operand image or a provider with a public certificate.
- The image has no SQL files. Tools that expect `CREATE EXTENSION` do not
  apply to this module.
