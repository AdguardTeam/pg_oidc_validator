# Integration tests

This directory contains two independent suites:

- `run.sh` covers multi-issuer workload identity authentication. It is the
  suite that `docs/explanation/workload-identity.md` describes.
- `artifact.sh` tests a packaged release archive: JWT validation, multiple
  issuers, identity mapping, JWKS caching and rotation, and TLS and non-TLS
  connections. It needs no browser and no Keycloak.

The two suites use different helper files and ports, so they can run one
after the other on the same machine.

## Requirements

- PostgreSQL 18 server and development files.
- `gcc` or `g++`, `make`, `openssl`, `curl`, `jq`.
- `python3`, `python3-jwt`, and `python3-cryptography`.

On Debian or Ubuntu, `ci/install-test-deps.sh` installs these packages.

## Run

Build and install the module, then run the artifact suite:

```sh
make USE_PGXS=1 with_llvm=no -j
sudo make USE_PGXS=1 with_llvm=no install
make USE_PGXS=1 with_llvm=no oauth_conn_test
test/integration/artifact.sh
```

The runner must be able to add a temporary CA to the system trust store
(`sudo update-ca-certificates`), or the certificate must already be trusted.
The suite uses the system store because libcurl in the PostgreSQL process
resolves the provider certificate there.

The suite starts PostgreSQL on port 55432 and the mock provider on port
9443. Both ports can be changed with environment variables.

## Environment

| Variable | Default | Meaning |
| --- | --- | --- |
| `PGBIN` | `pg_config --bindir` | PostgreSQL binaries |
| `OAUTH_CLIENT` | `./oauth_conn_test` | Token-injection client |
| `WORKDIR` | `test/integration/.work` | Scratch directory and logs |
| `PG_PORT` | `55432` | PostgreSQL port |
| `MOCK_PORT` | `9443` | Mock provider port |

The suite removes and recreates `WORKDIR`.

## Covered scenarios

- Valid RSA token over TLS.
- A `hostssl` rule rejects a non-TLS connection.
- Valid token on a `host` rule without TLS.
- A second issuer authenticates against the same server.
- EC key with an ES256 token.
- Scope in the `scp` array form.
- Empty `scope` in `pg_hba` disables scope validation.
- Token signed by another issuer is rejected.
- Expired token is rejected.
- Bad signature is rejected.
- Missing identity claim is rejected.
- Missing required scope is rejected.
- Wrong scope is rejected.
- Requesting a role that the identity map does not allow is rejected.
- JWKS response is served from the shared-memory cache.
- A rotated key is rejected while the old JWKS is cached.
- The rotated key is accepted after the cache expires.
- The previous key remains valid during a rotation overlap.

## Mock provider

`mock_oidc.py` serves four issuers over TLS:

- `/a` primary issuer, RSA and EC keys.
- `/b` second issuer for multi-issuer tests.
- `/c` issuer used for the empty-scope rule.
- `/d` issuer used for JWKS caching and rotation.

Each issuer exposes `/.well-known/openid-configuration`, `/jwks`, and a
test-only `/mint` endpoint. The `/admin` endpoints control rotation,
`Cache-Control` values, and request counters.

`start-mock.sh` generates a throwaway CA and server certificate in
`WORKDIR/certs`, starts the provider, and writes `WORKDIR/provider.env`.

## Inspect a failure

`run.sh` prints the tail of `WORKDIR/postgres.log` on failure. The full log,
the mock log, and the generated configuration remain in `WORKDIR`.

The PostgreSQL log runs at `debug2` level and includes the validator
decision for each connection.
