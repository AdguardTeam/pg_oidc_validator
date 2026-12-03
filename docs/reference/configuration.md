# Configuration reference

This document describes every configuration item of `pg_oidc_validator`, the
accepted values, and the resulting behavior. It is reference material. For a
task-oriented introduction, see
[Set up Kubernetes workload identity](../guides/kubernetes-workload-identity.md).

## Top-level PostgreSQL settings

| Setting | Value | Purpose |
| --- | --- | --- |
| `oauth_validator_libraries` | `pg_oidc_validator` | Permits the module as an OAuth validator. Required. |
| `authentication_timeout` | seconds | PostgreSQL aborts slow authentication attempts. See the time budget below. |

The module does not need `shared_preload_libraries`. It creates its shared
cache on first use.

Each authentication attempt stays within this budget: one discovery request,
one JWKS request, at most one rotation refresh, and at most two waits for other
backends, each bounded by the smaller of `http_timeout` and 5 seconds. With the
defaults, a single attempt therefore completes in about 40 seconds in the worst
case, which is below the default `authentication_timeout` of 60 seconds. An
attempt normally takes one cache lookup and no network access.

The module reads its configuration from PostgreSQL custom settings and from
`pg_hba.conf`. All settings that start with `pg_oidc_validator.` are read with
`SIGHUP` context: change them in `postgresql.conf` and run `pg_ctl reload`. New
connections use the new values.

## Choosing the validation mode

The module has two modes.

*Single-issuer mode* is the historical behavior. It is active when
`pg_oidc_validator.issuers` is empty. The module reads the issuer URL from the
`issuer` option of the matching `pg_hba.conf` line, downloads the OIDC discovery
document from that URL, and uses the JWKS endpoint that the document names. This
mode does not validate the token audience. Keep it for existing deployments. Do
not use it for new deployments.

*Multi-issuer mode* is active when `pg_oidc_validator.issuers` is not empty. In
this mode the module trusts only the issuers in the configuration, validates
each token against the issuer that the token names, and always validates the
audience. Use this mode for Kubernetes workload identity.

## `pg_oidc_validator.issuers`

Type: string. Default: empty. Context: `SIGHUP`.

A JSON array of trusted issuers. The value must be a single line. An example:

```conf
pg_oidc_validator.issuers = '[{"name":"prod-eu","profile":"workloads","issuer":"https://oidc.prod-eu.example.internal","jwks_uri":"https://oidc.prod-eu.example.internal/openid/v1/jwks","audiences":["agrd-postgres"],"kubernetes":true}]'
```

Each array element is an object with these fields:

| Field | Type | Required | Meaning |
| --- | --- | --- | --- |
| `name` | string | yes | Stable local identifier of the issuer. |
| `profile` | string | no | Trust profile. Default: the value of `name`. |
| `issuer` | string | yes | The exact value that the token `iss` claim must have. |
| `jwks_uri` | string | no | JWKS endpoint. When absent, OIDC discovery is used. |
| `audiences` | array of strings | yes | At least one audience that the token must carry. |
| `kubernetes` | boolean | no | Require a Kubernetes ServiceAccount identity. Default: `false`. |
| `identity_claims` | array of strings | no | Claims that compose the reported identity, in order. Default when absent: `["sub"]`; an explicit empty array is rejected. A Kubernetes issuer must use `sub`. |

The module rejects the whole configuration, and all OAuth authentication fails,
when any of these rules is violated:

- `identity_claims` is not a JSON array, is an explicitly empty array, has more than 4 entries, repeats a claim, or names a claim that is not `[A-Za-z0-9._-]` starting with a letter or digit.
- An entry has an unknown field, or a field has the wrong type.
- `name` is empty, longer than 64 characters, or contains a character other
  than `[A-Za-z0-9._-]`. The first character must be a letter or a digit.
- `profile` violates the same character rules as `name`.
- Two entries have the same `name`, or the same `issuer` value.
- `issuer` is empty, longer than 1024 characters, or contains a space or a
  non-printable character.
- `audiences` has no element, more than 16 elements, or an element that is
  empty, longer than 256 characters, or not printable ASCII without spaces.
- `jwks_uri` uses a scheme other than `https://`, `file://`, or an absolute
  path. Plain `http://` is accepted only when
  `pg_oidc_validator.allow_insecure_http` is on.
- `jwks_uri` is absent and `issuer` is not an `http(s)://` URL.

The issuer URL is used as a string. The module does not add or remove a
trailing slash, does not change case, and does not normalize the URL. Two
issuers must publish different `issuer` values. See
[Trust profiles](#trust-profiles).

`jwks_uri` accepts these forms:

- `https://host/path`: fetched with normal certificate verification.
- `file:///absolute/path` or `/absolute/path`: read from the local filesystem.
  Use this form for disconnected environments.

When an entry has no `jwks_uri`, the module uses OIDC discovery. It requires the
discovery document to name the configured issuer and to point to an `https://`
JWKS URL (or `http://` when `allow_insecure_http` is on). A discovery document
cannot point at a local file.

The module never reads key URLs from the token. It does not follow `jku`,
`x5u`, `jwk`, or HTTP redirects.

## `pg_oidc_validator.jwks_cache_ttl`

Type: integer, seconds. Default: `600`. Range: `0` to `86400`. Context:
`SIGHUP`.

The time that a fetched JWKS stays fresh. A fresh JWKS is used without a network
request. When it expires, the next authentication attempt tries to refresh it.
The value `0` means that every authentication attempt tries a refresh, but the
refresh throttle still limits the request rate.

## `pg_oidc_validator.jwks_max_stale`

Type: integer, seconds. Default: `3600`. Range: `0` to `86400`. Context:
`SIGHUP`.

The time after the end of `jwks_cache_ttl` during which a previously fetched
JWKS stays usable when a refresh fails. After this period the cached keys are
discarded and authentication fails until the endpoint answers. The value `0`
disables the use of stale keys.

## `pg_oidc_validator.jwks_refresh_interval`

Type: integer, seconds. Default: `30`. Range: `1` to `3600`. Context: `SIGHUP`.

The minimum time between two JWKS requests for one issuer. The limit is global
across all backends. It limits the load that unknown key IDs and failing
endpoints can cause. A new signing key can be rejected for up to this period
after it appears in the issuer's JWKS.

## `pg_oidc_validator.http_timeout`

Type: integer, seconds. Default: `10`. Range: `1` to `60`. Context: `SIGHUP`.

The total time limit for one OIDC discovery or JWKS request. The connect phase
uses the smaller of this value and 5 seconds. The value must be lower than
`authentication_timeout`.

## `pg_oidc_validator.clock_skew`

Type: integer, seconds. Default: `30`. Range: `0` to `300`. Context: `SIGHUP`.

The allowance for clock differences when the module compares `exp`, `nbf`, and
`iat` with the local time.

## `pg_oidc_validator.ca_bundle`

Type: string. Default: empty. Context: `SIGHUP`.

The path to a PEM file with the certificate authorities that the module trusts
for OIDC and JWKS requests. When the value is empty, the module uses the trust
store of libcurl and OpenSSL. Set this value when the issuer uses a private
certificate authority and the operating system trust store does not contain it.

The module always verifies HTTPS certificates. It has no option to disable
verification.

## `pg_oidc_validator.allow_insecure_http`

Type: boolean. Default: `off`. Context: `SIGHUP`.

Permit `http://` for OIDC discovery and JWKS retrieval of the issuers in
`pg_oidc_validator.issuers`. When the value is `off`, only `https://` and local
files are accepted for those issuers. Single-issuer mode keeps its historical
behavior and does not apply this setting. Enable it only for an endpoint
that cannot serve HTTPS. A plain HTTP JWKS endpoint lets anyone who can change
the network traffic supply signing keys, so the module must trust the path
between the server and the endpoint.

## `pg_oidc_validator.authn_field`

Type: string. Default: `sub`. Context: `SIGHUP`.

Single-issuer mode only. The token claim that the module reports as the
authenticated identity. Multi-issuer mode always uses `sub`.

## `pg_oidc_validator.discovery_url_override`

Type: string. Default: empty. Context: `SIGHUP`.

Single-issuer mode only. A URL to use for OIDC discovery and JWKS retrieval
instead of the `issuer` option of the `pg_hba.conf` line. The module still
compares the `iss` claim with that option.

## pg_hba.conf

The `oauth` method has these options:

| Option | Required | Meaning |
| --- | --- | --- |
| `issuer` | yes | In multi-issuer mode, the exact `issuer` value of one configured entry. |
| `scope` | yes | Space-separated list of required scopes. Empty (`scope=""`) disables scope validation. |
| `map` | no | The `pg_ident.conf` map that PostgreSQL applies to the identity. |
| `validator` | no | Needed only when `oauth_validator_libraries` lists several modules. |
| `delegate_ident_mapping` | no | Not supported. The module rejects lines with this option. |

Example lines:

```conf
# Cluster workloads: several issuers share the "workloads" profile.
hostnossl all all 10.0.0.0/8 oauth issuer=https://oidc.prod-eu.example.internal scope="" map=workloads

# A rule that trusts only the development cluster and requires one scope.
host      all dnsbackend_dev 10.0.0.0/8 oauth issuer=https://oidc.dev.example.internal scope="database" map=workloads
```

### Trust profiles

Issuers with the same `profile` value are trusted by the same rules. To trust
several Kubernetes clusters in one rule, give their entries the same profile,
and set `issuer` in the rule to the issuer URL of any entry in that profile.
This is the only way to trust more than one issuer in one rule. PostgreSQL stops
at the first `pg_hba.conf` line that matches the connection, so several lines
with different issuers do not act as a fallback chain.

When `profile` is absent, the profile is the value of `name`. Such an entry is
trusted only by rules that name its own issuer URL.

The `issuer` value in `pg_hba.conf` must be an `https://` URL that libpq can
use as an OIDC discovery base. PostgreSQL sends this value to clients that
request the OIDC configuration. A client that uses the value `*` or a list of
names receives an invalid discovery URL and fails before it sends a token.

### Scope validation

A token must contain all scopes that `scope` lists. The module reads the `scope`
and `scp` claims, as a space-separated string or as an array. Kubernetes
projected ServiceAccount tokens have no OAuth scopes. Use `scope=""` for a rule
that accepts such tokens. `scope=""` disables scope validation for that rule
only.

## pg_ident.conf

PostgreSQL compares `SYSTEM-USERNAME` in `pg_ident.conf` with the identity that
the module reports. The identity has this form:

```text
<issuer name>:<subject>
```

For a Kubernetes projected ServiceAccount token:

```text
prod-eu:system:serviceaccount:prod:dnsbackend-service
dev:system:serviceaccount:dev:dnsbackend-service
```

The subject comes from the verified `sub` claim. The issuer name comes from the
local configuration, not from the token. Two clusters that use the same
namespace and ServiceAccount name therefore produce different identities.

An issuer entry can set `identity_claims` to compose the subject from one or
more claims. This is for providers whose `sub` claim is not stable or readable,
for example a Vault identity token, whose `sub` is the random Vault entity ID:

```conf
pg_oidc_validator.issuers = '[{"name":"vault","issuer":"https://vault.example/v1/identity/oidc","jwks_uri":"https://vault.example/v1/identity/oidc/.well-known/keys","audiences":["agrd-postgres"],"identity_claims":["cluster","kubernetes_namespace","service"]}]'
```

The module joins the claim values with `:` and prefixes the issuer name, so the
identity above becomes `vault:vibe:dev-tools:httpdebugger-service`. Every
listed claim must be a non-empty printable ASCII string without `:`; spaces are
allowed. A missing claim, a colon inside a value, or a value longer than 512
characters rejects the token, and so does a composed identity longer than 2116
characters. The default when the field is absent is `["sub"]`; an explicit
`["sub"]` behaves identically to omitting the field, and an explicit empty list
is rejected. A Kubernetes issuer must leave the field absent or set `["sub"]`;
its ServiceAccount checks always use the `sub` claim.

`SYSTEM-USERNAME` is a literal string. PostgreSQL treats it as a regular
expression only when it starts with `/`. The colon has no special meaning in
`pg_ident.conf` and needs no quoting. Quote the field when it contains a space.

Example:

```conf
# MAPNAME   SYSTEM-USERNAME                                        DATABASE-USERNAME
workloads   prod-eu:system:serviceaccount:prod:dnsbackend-service  dnsbackend_prod
workloads   prod-us:system:serviceaccount:prod:dnsbackend-service  dnsbackend_us
workloads   dev:system:serviceaccount:dev:dnsbackend-service       dnsbackend_dev
```

A valid token does not authorize a role by itself. Without a matching
`pg_ident.conf` entry, PostgreSQL rejects the connection and writes
`no match in usermap` to the server log.

## Logging

The module writes authentication failures at `COMMERROR`, which goes to the
server log only. It writes no token contents, no authorization headers, and no
untrusted claim strings without escaping. Successful authentication is logged at
`DEBUG1`, except for PostgreSQL's own `log_connections` line, which contains the
identity.

Useful messages:

| Message | Meaning |
| --- | --- |
| `token issuer "<value>" is not trusted by this authentication rule` | The token issuer is not in the rule's profile, or `pg_hba.conf` names an issuer that is not configured. |
| `token audience [...] is not allowed for issuer "<name>"` | The token `aud` claim does not contain a configured audience. |
| `token has expired` | `exp` is in the past, including the clock skew allowance. |
| `token has no usable subject (sub) claim` | `sub` is missing, empty, or contains characters that are not printable ASCII. |
| `token subject does not match the kubernetes.io claims` | The `sub` claim and the `kubernetes.io` object name different workloads. |
| `no usable signing key for kid "<value>"` | The issuer's JWKS has no key with this ID. |
| `JWT signature verification failed` | A key with the token's ID exists, but the signature is not valid. |
| `failed to fetch JWKS ...` | The JWKS endpoint did not answer, or the answer was not valid JSON. |
| `pg_oidc_validator.issuers is not valid JSON` | The configuration cannot be parsed. |
