# Set up Kubernetes workload identity

This guide configures PostgreSQL 18 to accept projected Kubernetes ServiceAccount
tokens from one or more Kubernetes clusters and to map each workload to a
PostgreSQL role. It assumes that the module is installed and that PostgreSQL 18
is running. For the full list of settings, see the
[configuration reference](../reference/configuration.md).

## Prerequisites

- PostgreSQL 18 with `oauth_validator_libraries = 'pg_oidc_validator'`.
- Network access from the database server to the JWKS endpoint of every
  Kubernetes cluster, or a local JWKS file for each cluster.
- The certificate authority of the JWKS endpoint in the operating system trust
  store, or the path to a PEM bundle for
  `pg_oidc_validator.ca_bundle`.
- A database role for every workload that must connect.

## 1. Make the issuer URLs unique

Kubernetes sets the `iss` claim of a ServiceAccount token to the value of
`--service-account-issuer` of its API server. The module uses this value to
select the signing keys, so two clusters with the same value cannot be told
apart.

1. Read the issuer of each cluster:

   ```bash
   kubectl get --raw /.well-known/openid-configuration | jq -r .issuer
   ```

2. Confirm that every cluster has a different value. If two clusters use the
   same value, change `--service-account-issuer` in the API server configuration
   of one of them and restart its API server. Do not add both clusters to the
   module until their issuer values differ.

The issuer must be an `https://` URL. Deployments that cannot publish the
JWKS endpoint can set `jwks_uri` to an internal endpoint or to a local file.

3. Find the JWKS URL of each cluster:

   ```bash
   kubectl get --raw /.well-known/openid-configuration | jq -r .jwks_uri
   ```

## 2. Configure the trusted issuers

Add the issuers to `postgresql.conf` as one line. Give clusters that must be
trusted by the same `pg_hba.conf` rule the same `profile`:

```conf
oauth_validator_libraries = 'pg_oidc_validator'

pg_oidc_validator.issuers = '[{"name":"prod-eu","profile":"workloads","issuer":"https://oidc.prod-eu.example.internal","jwks_uri":"https://oidc.prod-eu.example.internal/openid/v1/jwks","audiences":["agrd-postgres"],"kubernetes":true},{"name":"prod-us","profile":"workloads","issuer":"https://oidc.prod-us.example.internal","jwks_uri":"https://oidc.prod-us.example.internal/openid/v1/jwks","audiences":["agrd-postgres"],"kubernetes":true},{"name":"dev","profile":"dev","issuer":"https://oidc.dev.example.internal","jwks_uri":"https://oidc.dev.example.internal/openid/v1/jwks","audiences":["agrd-postgres"],"kubernetes":true}]'

pg_oidc_validator.ca_bundle = '/etc/pg-oidc/internal-ca.pem'
pg_oidc_validator.clock_skew = 30
```

The `audiences` value must match the audience that the workload requests when it
obtains the token. Set `kubernetes` to `true` for Kubernetes issuers. The module
then requires a ServiceAccount subject and checks it against the
`kubernetes.io` claims.

Reload the configuration:

```bash
pg_ctl reload -D "$PGDATA"
```

## 3. Create the roles and grants

Create one role for each workload. Permissions stay in standard PostgreSQL
objects:

```sql
CREATE ROLE dnsbackend_prod LOGIN;
CREATE ROLE dnsbackend_us LOGIN;
CREATE ROLE dnsbackend_dev LOGIN;

GRANT SELECT ON ALL TABLES IN SCHEMA public TO dnsbackend_prod, dnsbackend_us;
GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA public TO dnsbackend_dev;
```

## 4. Add the authentication rules

Add rules to `pg_hba.conf`:

```conf
# Production workloads from two clusters.
hostnossl all all 10.100.0.0/16 oauth issuer=https://oidc.prod-eu.example.internal scope="" map=workloads

# Development workloads from one cluster. Use a range that does not overlap the
# production rule above.
host      all all 10.101.0.0/16 oauth issuer=https://oidc.dev.example.internal scope="" map=workloads
```

The `issuer` value is the URL of one entry in the profile. PostgreSQL sends it
to clients that ask for the OIDC configuration. It must be an `https://` URL.

Use `scope=""`. Kubernetes ServiceAccount tokens have no OAuth scope claim. Set a
scope only for rules that must reject tokens without it.

## 5. Map workloads to roles

Add the identities to `pg_ident.conf`. The identity is the issuer name, a colon,
and the token subject:

```conf
# MAPNAME   SYSTEM-USERNAME                                        DATABASE-USERNAME
workloads   prod-eu:system:serviceaccount:prod:dnsbackend-service  dnsbackend_prod
workloads   prod-us:system:serviceaccount:prod:dnsbackend-service  dnsbackend_us
workloads   dev:system:serviceaccount:dev:dnsbackend-service       dnsbackend_dev
```

Reload the configuration:

```bash
pg_ctl reload -D "$PGDATA"
```

## 6. Obtain a token and connect

In a workload pod, request a projected token with the audience from the
configuration:

```yaml
volumes:
  - name: postgres-token
    projected:
      sources:
        - serviceAccountToken:
            path: token
            audience: agrd-postgres
            expirationSeconds: 3600
```

Read the token and connect with a client that supplies it. `psql` starts the
interactive device flow and cannot inject a pre-issued token, so use a client
that installs the `PQAUTHDATA_OAUTH_BEARER_TOKEN` hook. This repository
contains a small example client:

```bash
# Build the example token-hook client in the repository.
make USE_PGXS=1 oauth_conn_test

TOKEN=$(cat /var/run/secrets/tokens/token)
./oauth_conn_test \
  "host=postgres.example.internal dbname=app user=dnsbackend_prod sslmode=disable oauth_issuer=https://oidc.prod-eu.example.internal oauth_client_id=ignored" \
  'SELECT current_user, system_user' "$TOKEN"
```

`libpq` requires `oauth_issuer` and `oauth_client_id` before it calls the
application token hook. PgBouncer sends the token itself and does not need these
parameters. See `src/oauth_conn_test.cpp` for the hook implementation.

The expected result:

```text
 dnsbackend_prod | oauth:prod-eu:system:serviceaccount:prod:dnsbackend-service
```

## 7. Test the rejection cases

Run these checks after the first successful connection:

1. Connect with a production token as `dnsbackend_dev`. PostgreSQL rejects the
   connection because the token issuer is not in the rule's profile.
2. Connect with a production token as a role without a mapping. PostgreSQL
   writes `no match in usermap` and rejects the connection.
3. Change the token audience to `kubernetes-api`. The module rejects the token
   with `token audience ... is not allowed`.

## 8. Handle signing key rotation

Nothing is required. When a token names a key ID that the cached JWKS does not
contain, one backend fetches the JWKS again. The other backends wait for that
fetch. The refresh throttle limits the request rate to one request for each
`jwks_refresh_interval` for each issuer. A token that uses a new key can be
rejected for up to that interval.

## 9. Change the trust configuration

| Change | Action |
| --- | --- |
| Add or remove an issuer, audience, profile, or JWKS URL | Edit `postgresql.conf` and reload. |
| Change `pg_hba.conf` or `pg_ident.conf` | Edit the file and reload. |
| Change `pg_oidc_validator.ca_bundle` | Install the new file and reload. |
| Replace the module library | Restart PostgreSQL. |

Removing an issuer stops new authentication through it after the reload.
Connections that are already open stay open until the client closes them. PostgreSQL
does not end a session when its token expires or its issuer is removed.

## 10. Install on CloudNativePG

Use the OCI extension image. It contains only the validator and the runtime
libraries that the CloudNativePG image does not provide, so the official
CloudNativePG PostgreSQL image stays unchanged. The `examples/cloudnativepg`
directory contains a complete example.

Reference the extension and the settings in the `Cluster` resource:

```yaml
apiVersion: postgresql.cnpg.io/v1
kind: Cluster
metadata:
  name: workloads
spec:
  imageName: ghcr.io/cloudnative-pg/postgresql:18.7-standard-bookworm
  postgresql:
    extensions:
      - name: oidc-validator
        image:
          reference: ghcr.io/adguardteam/pg_oidc_validator:18-bookworm-v1.1.0-adg.1
        ld_library_path:
          - system
    parameters:
      oauth_validator_libraries: pg_oidc_validator
      "pg_oidc_validator.issuers": '[{"name":"prod-eu","profile":"workloads","issuer":"https://oidc.prod-eu.example.internal","jwks_uri":"https://oidc.prod-eu.example.internal/openid/v1/jwks","audiences":["agrd-postgres"],"kubernetes":true}]'
      "pg_oidc_validator.ca_bundle": /etc/pg-oidc/internal-ca.pem
    pg_hba:
      - hostnossl all all 10.0.0.0/8 oauth issuer=https://oidc.prod-eu.example.internal scope="" map=workloads
  managed:
    roles:
      - name: dnsbackend_prod
        ensure: present
        login: true
```

Add the internal certificate authority and the `pg_ident.conf` map with the
mechanisms that your CloudNativePG deployment already uses for configuration
files and secrets.

CloudNativePG adds `/extensions/oidc-validator/lib` to
`dynamic_library_path`. The image ships `libcurl.so.4` in `system/`, so
`ld_library_path: [system]` is required. See [CNPG.md](../CNPG.md) for
the supported tags, Kubernetes requirements, and the upgrade and rollback
procedure.

CloudNativePG runs the container as a non-root user. The module needs no write
access, no additional binary, and no privileged operation. It is a shared
library that PostgreSQL loads on demand.
