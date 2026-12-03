# pg_oidc_validator

OAuth validator library for PostgreSQL 18

This library should support most providers that implement OIDC and provide a valid JWT as an access token.
It also accepts Kubernetes projected ServiceAccount tokens from several
independent clusters, with a trust configuration that is separate for each
cluster.

## Getting started

### CloudNativePG

Use the OCI extension image with the CloudNativePG ImageVolume extension
mechanism. The official CloudNativePG PostgreSQL image stays unchanged:

```yaml
spec:
  postgresql:
    extensions:
      - name: oidc-validator
        image:
          reference: ghcr.io/adguardteam/pg_oidc_validator:18-trixie-v1.1.0-adg.3
        ld_library_path:
          - system
    parameters:
      oauth_validator_libraries: pg_oidc_validator
```

See [docs/CNPG.md](docs/CNPG.md) for supported tags, the compatibility
matrix, Kubernetes requirements, upgrade and rollback procedures, and the
test procedure.

### Release archives

AdGuard publishes versioned archives on the
[releases page](https://github.com/AdguardTeam/pg_oidc_validator/releases).
Each archive contains the shared library for one PostgreSQL major version
and one CPU architecture.

Supported platforms:

- PostgreSQL 18.
- Linux `amd64` and Linux `arm64`.
- glibc 2.38 or newer (Debian 13 trixie baseline), OpenSSL 3, and a libcurl built with OpenSSL.

For each archive, download the file and the `SHA256SUMS` asset from the
same release, verify the checksum, extract the archive, and install
`lib/pg_oidc_validator.so` into the PostgreSQL library directory:

```sh
sha256sum -c SHA256SUMS --ignore-missing
tar -xzf pg_oidc_validator-v<version>-pg18-linux-<arch>.tar.gz
install -m 0755 lib/pg_oidc_validator.so "$(pg_config --pkglibdir)/pg_oidc_validator.so"
```

The archive also contains `BUILD-INFO.json`, which records the source
commit, the upstream base revision, the compiler, and the runtime packages.

See [docs/reference/ARTIFACTS.md](docs/reference/ARTIFACTS.md) for the
artifact format and [docs/RUNTIME.md](docs/RUNTIME.md) for the runtime
dependencies.

### Building from Source

To build and install from sources, use `make USE_PGXS=1 install -j`.

  > **__NOTE__:** A C++23 compiler and standard library is required to build pg_oidc_validator.

## Configuration

1. Enable the validator in `postgresql.conf`:
  ```
  oauth_validator_libraries=pg_oidc_validator
  ```
2. Add entries to `pg_hba.conf` that enables OAuth authentication.
  Example:
  ```
  host    all             all             127.0.0.1/32            oauth	scope="openid testScope",issuer=https://url.to.the.oidc.issuer
  ```
3. Restart the server
```
pg_ctl -D <datadir> restart
```

## Configuration variables

### pg_oidc_validator.authn_field

This variable controls which field of the provided JWT token is used for identity mapping.
By default this is the `sub` claim, as most providers allow the configuration of this claim to provide different user fields.

In some cases however the `sub` claim is fixed to a randomly generated, application specific identifier which is non known before a user first connects to the application.
This is not practical for mapping provider users to PostgreSQL users in a map file.
Selecting a different `authn_field`, such as `email` allows an easy to use persistent mapping in this case.

### pg_oidc_validator.discovery_url_override

This variable overrides the URL the validator uses for communication with the OIDC provider.
It is mainly intended for testing, but can be also used in environment where the provider has a different external/internal URL.

Setting this variable doesn't change the issuer used during JWT validation.

## Kubernetes workload identity

The module can authenticate workloads that run in several Kubernetes clusters
against one PostgreSQL instance. Each cluster is an explicitly trusted issuer
with its own JWKS endpoint and audience list. The authenticated identity is the
local issuer name, a colon, and the token subject, for example
`prod-eu:system:serviceaccount:prod:dnsbackend-service`.

Minimal `postgresql.conf` entry:

```conf
oauth_validator_libraries = 'pg_oidc_validator'
pg_oidc_validator.issuers = '[{"name":"prod-eu","profile":"workloads","issuer":"https://oidc.prod-eu.example.internal","jwks_uri":"https://oidc.prod-eu.example.internal/openid/v1/jwks","audiences":["agrd-postgres"],"kubernetes":true}]'
```

Minimal `pg_hba.conf` entry:

```conf
hostnossl all all 10.0.0.0/8 oauth issuer=https://oidc.prod-eu.example.internal scope="" map=workloads
```

Minimal `pg_ident.conf` entry:

```conf
workloads   prod-eu:system:serviceaccount:prod:dnsbackend-service  dnsbackend_prod
```

The empty `scope` is correct for Kubernetes tokens, which have no OAuth scope
claim. Audience validation is always enabled for configured issuers.

## Usage

Use a connection string with OAuth to connect to the server.

Example with `psql`:

```
psql 'host=127.0.0.1 dbname=name oauth_issuer=https://url.to.the.oidc.issuer oauth_client_id=client-id-registered-in-provider oauth_client_secret=optional-client-secret'
```

  > **__NOTE__:** `oauth_client_secret` is only necessary if the provider is configured to require one.

## OIDC provider specific instructions

### Keycloak
Keycloak is easy to run locally using podman or docker for trying things out.

Remember to enable the OAuth 2 device flow for the client configured in Keycloak, since that's the only OAuth flow the command line tools support.

The below example is for a client with id "postgres" and an included scope called "database" being allowed to login with the PostgreSQL access role `rolename`.

Example HBA entry:
```
host	all	rolename	127.0.0.1/32	oauth	scope="database",issuer=https://127.0.0.1:8080/realms/master
```

Connection example:
```
psql 'host=127.0.0.1 dbname=name user=rolename oauth_issuer=https://127.0.0.1:8080/realms/master oauth_client_id=postgres'
```

### Microsoft / Entra ID
* `oauth_issuer` for postgres should be `https://login.microsoftonline.com/<tenant_id>/v2.0`
* It generates different JWTs for providers without custom scopes and with custom scopes.
  The library can only validate JWTs with custom scopes; use the full scope name (api://<application id>/<scope name>) in the `scope` parameter in `pg_hba.conf`

## Google OIDC
Google has some quirks which are currently not supported by the libpq device code implementation.
It is only usable with custom clients that do not rely on the internal device flow.

## Dex
Dex doesn't support OAuth scopes, it doesn't include the parameter in the tokens.
While the use of scopes is strongly recommended for OAuth, and the parameter is required in pg_hba, it can be the empty string.
Specifying `scope=""` disables scope validation.

## Documentation

- [Configuration reference](docs/reference/configuration.md): every setting,
  `pg_hba.conf` and `pg_ident.conf` option, identity format, and log message.
- [Set up Kubernetes workload identity](docs/guides/kubernetes-workload-identity.md):
  the end-to-end procedure, including CloudNativePG.
- [About workload identity authentication](docs/explanation/workload-identity.md):
  trust model, validation rules, cache architecture, and security analysis.
- [CloudNativePG example](examples/cloudnativepg/README.md): example
  `Cluster` manifest that mounts the extension image.
- [Real Kubernetes token test](test/integration/k8s/README.md): procedure with
  real projected ServiceAccount tokens.

## Testing

The repository has these test suites:

- `test/integration/run.sh` covers multi-issuer workload identity
  authentication against a real PostgreSQL 18 server and a local OIDC
  provider. It needs PostgreSQL 18 server and client binaries.
- `test/integration/artifact.sh` validates a packaged release archive. It
  covers JWT validation, multiple issuers, identity mapping, JWKS caching
  and rotation, and TLS and non-TLS connections. It needs no browser.
- `test/unit` builds two unit binaries; run both with
  `make -C test/unit check` or `make USE_PGXS=1 unit-tests`.
- [test/README.md](test/README.md) describes the upstream Keycloak
  device-flow suite, which uses a browser.
- [test/cnpg](test/cnpg/README.md) tests the OCI extension image inside the
  CloudNativePG PostgreSQL image, and [test/k8s](test/k8s/README.md) tests
  the ImageVolume mechanism with CloudNativePG.

## Documentation

- [Continuous integration](docs/CI.md): build and test matrix, runners,
  limitations, and local reproduction.
- [Release artifacts](docs/reference/ARTIFACTS.md): names, layout,
  metadata, checksums, versioning, and tested images.
- [Releasing](docs/RELEASING.md): tag, approve, and publish a release.
- [Upstream synchronization](docs/UPSTREAM.md): upstream base, how to
  update it, and how to contribute a fix upstream.
- [Runtime dependencies](docs/RUNTIME.md): ELF audit, packages, and
  static linking decisions.
- [CloudNativePG extension image](docs/CNPG.md): image tags, cluster
  configuration, runtime libraries, Kubernetes requirements, upgrade and
  rollback.
- [CloudNativePG tests](test/cnpg/README.md): container test for the image
  and [test/k8s](test/k8s/README.md) for the ImageVolume mechanism.
- [Workload identity explanation](docs/explanation/workload-identity.md) and
  [Kubernetes guide](docs/guides/kubernetes-workload-identity.md): the
  multi-issuer trust model, validation rules, cache architecture, and
  security analysis.
- [CloudNativePG example](examples/cloudnativepg/README.md): example
  `Cluster` manifest that mounts the extension image.
- [Real Kubernetes token test](test/integration/k8s/README.md): procedure with
  real projected ServiceAccount tokens.

## Examples

Examples can be found in the `examples` folder.
Currently there's only a single [Keycloak](examples/keycloak/README.md) example.
