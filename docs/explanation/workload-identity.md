# About workload identity authentication

This document explains why the module works as it does: the trust model, the
validation rules, the cache architecture, the effect of the PostgreSQL process
model, and the security trade-offs. It is explanation, not instructions. For
settings, see the [configuration reference](../reference/configuration.md). For
a procedure, see the
[setup guide](../guides/kubernetes-workload-identity.md).

## The problem

A central PostgreSQL 18 cluster serves applications that run in several
independent Kubernetes clusters. Each application reaches PostgreSQL through
PgBouncer, which sends a projected ServiceAccount token as a SASL OAUTHBEARER
bearer credential. PostgreSQL must accept the token, prove that a trusted
cluster signed it, and map the workload to a role.

The token has these properties:

- It is a signed JWT, not an opaque token. Validation can happen offline.
- Its `iss` claim is the ServiceAccount issuer of its cluster. Clusters
  configure this value independently.
- It has no OAuth `scope` claim. Kubernetes does not issue that claim.
- It names a projected pod, but the pod may be replaced at any time.
- Its signing keys rotate. A rotation must not require a PostgreSQL restart.

## What the module already provided

The module started as a validator for interactive OIDC providers. These parts
were correct for the new use case and were reused without changes:

- The PostgreSQL 18 validator API integration: `_PG_oauth_validator_module_init`,
  the `validate_cb` callback, `authn_id`, and the `authorized` flag.
- JWT parsing and signature verification through the bundled `jwt-cpp` 0.7.1
  library, including RSA and ECDSA keys built from JWK components.
- OIDC discovery, JWKS retrieval through libcurl, and a shared-memory HTTP cache
  keyed by URL.
- Scope validation from the `pghba.conf` `scope` option, with the empty value as
  an explicit opt-out.
- The hook that makes `pg_ident.conf` applicable to `authn_id`.

These parts were missing or unsuitable:

| Area | State before | Change |
| --- | --- | --- |
| Multiple issuers | One issuer for each `pg_hba.conf` line | A list of trusted issuers, selected by trust profile |
| Audience | Not validated | Mandatory for every configured issuer |
| Multiple audiences in a token | Not considered | String and array forms accepted, one match is enough |
| Algorithms | Included HMAC keys from a JWKS | Asymmetric algorithms only in the new path |
| Token time claims | Checked by `jwt-cpp` with no skew allowance | Explicit checks with a configurable skew and clear errors |
| Kubernetes claims | Not examined | Subject shape and `kubernetes.io` consistency checks |
| Identity | One claim, without issuer qualification | `<issuer name>:<subject>` |
| Cache lifetime | Followed `Cache-Control` only | Explicit fresh, stale, and refresh limits for each issuer |
| Key rotation | A fetch on every authentication attempt, or a stale cache | One throttled refresh, then a retry |
| Concurrent refresh | Each backend fetched on its own | One backend fetches, the others wait for the result |
| HTTP client | No scheme limit, no size limit, no interrupt check | Scheme allowlist, size limit, timeouts, interrupt check |

## Why several `pg_hba.conf` lines do not work

PostgreSQL selects one `pg_hba.conf` line for a connection and calls the
validator once with the `issuer` and `scope` options of that line. It does not
try the next line when the validator rejects a token. Two lines with different
issuers therefore give one trusted issuer for each address range, not a list of
trusted issuers.

The validator API also has no field for a list of issuers. The module reads the
`issuer` option of the selected line, so a list must travel in the module's own
configuration.

## Trust model

Three inputs define what the module trusts:

1. The explicit issuer list in `pg_oidc_validator.issuers`. Each entry has a
   local name, an exact issuer URL, an audience list, and a JWKS source.
2. The JWKS document at the configured endpoint. The module accepts only
   signature keys from that document.
3. The `pg_hba.conf` rule. Its `issuer` value selects one configured entry, and
   the rule trusts every entry with the same profile.

The unverified `iss` claim has one use: to select one entry from the trusted
list. The module never adds a trust anchor because a token names it. It never
reads `jku`, `x5u`, `jwk`, or any other URL from the token, and it does not
follow HTTP redirects. A token from an unknown issuer is rejected before any
network request.

Keys belong to one issuer. The cache key contains the issuer name, and a cached
document is valid only for the URL that produced it. Two issuers that publish
the same key ID therefore cannot use each other's keys, and a configuration
change that points an issuer to a new JWKS URL cannot reuse the old document.

### Profiles

A profile is a set of issuers that one rule trusts. The `profile` field defaults
to the issuer name, so by default an entry is trusted only by rules that name its
own issuer URL. Two clusters that must share a rule get the same profile value.

This is the smallest mechanism that satisfies both requirements: several
issuers in one rule, and a rule that trusts one issuer only. It is not a policy
language: there are no conditions, no nesting, and no expressions.

### Why issuer URLs must be unique

The `iss` claim is the only value that identifies a cluster. A ServiceAccount
token contains the pod name and the ServiceAccount UID, but neither is a trust
anchor: an attacker who can create a pod can change them. Two clusters that use
the same `--service-account-issuer` value are indistinguishable to the module,
so the configuration rejects duplicate issuer URLs. Before such clusters can use
this architecture, one of them must be configured with a unique issuer URL.

## JWT validation rules

The module applies these rules in this order:

1. The token is not empty and shorter than 16 KiB.
2. The token has three base64url segments and a JSON header and payload.
3. The header has an `alg` value from this list: `RS256`, `RS384`, `RS512`,
   `PS256`, `PS384`, `PS512`, `ES256`, `ES384`, `ES512`. `none` and the HMAC
   family are rejected.
4. The payload has `exp` and `iat` numbers, and they are consistent with the
   current time and the configured clock skew. A token that fails here is
   rejected before any network request. `nbf` is checked when it is present.
5. The `iss` claim exactly equals the issuer URL of one entry in the rule's
   profile.
6. The token has a `kid`, and the issuer's JWKS has exactly one usable key with
   that ID and a compatible type, curve, and declared algorithm. A token without
   `kid` is accepted only when exactly one key can verify it.
7. The signature is valid for that key.
8. The audience claim, as a string or an array of strings, contains at least one
   configured audience for the issuer.
9. The subject is non-empty printable ASCII without spaces and at most 512
   characters.
10. If the issuer has `kubernetes` set, the subject is
    `system:serviceaccount:<namespace>:<name>`, and the `kubernetes.io` object
    names the same namespace and ServiceAccount. When the `kubernetes.io` object
    is present, it must always agree with the subject.
11. The identity is not longer than the issuer name limit (64 characters), a
    separator, and the configured identity claims (at most four 512-character
    values joined by separators): 2116 characters.

The signature is checked before the audience, subject, and Kubernetes checks, so
those decisions use verified data. The time checks are the one exception that
runs earlier, and they can only reject a token.

Every rejection writes one `COMMERROR` line. The line contains claim values only
after they are limited to printable characters and 128 characters of length.

## Authenticated identity

The reported identity is:

```text
<issuer name>:<subject>
```

The issuer name is a local identifier with a restricted character set, so the
first colon always separates the local part from the subject. The mapping is
injective: two different (issuer, subject) pairs cannot produce the same string.
A subject that itself contains colons does not collide with another issuer's
identity, because the issuer prefix is always local.

The identity has these properties:

- It is stable across token rotation: `sub` does not change.
- It is stable across pod replacement: `sub` does not contain the pod name.
- It does not depend on the ServiceAccount UID, which changes when a
  ServiceAccount is deleted and recreated.
- It is usable in `pg_ident.conf` without quoting, because it contains no spaces.

The module does not use the `kubernetes.io` claims to build the identity. It uses
them only to detect a token whose two descriptions of the workload disagree. A
normalized form such as `prod-eu:prod:dnsbackend-service` was considered and
rejected: it adds a second identity format, and it would break the token subject
apart in a way that is specific to Kubernetes.

## JWKS cache architecture

The cache lives in dynamic shared memory, not in each backend. PostgreSQL 18
provides named dynamic shared memory segments without
`shared_preload_libraries`, and the module reuses the shared hash table that the
previous release already used for discovery documents. An entry holds the
following data:

| Field | Purpose |
| --- | --- |
| Key | `jwks:<name>`, `discovery:<name>`, or `refresh:<kind>:<name>` |
| Source | The URL that produced the payload |
| Payload | Up to 32 KiB of JSON |
| `fresh_until` | Time until which the payload is used without a network request |
| `usable_until` | Time until which the payload is used when a refresh fails |

A load follows this sequence:

1. A fresh entry is returned immediately.
2. An entry past `fresh_until` starts a refresh. The backend tries to take the
   refresh slot for the issuer. The slot is a second cache entry with a lifetime
   of `jwks_refresh_interval`.
3. The backend that takes the slot fetches the document and replaces the entry.
   A failure leaves the old entry in place and the caller uses it until
   `usable_until`.
4. A backend that cannot take the slot uses a stale entry when one is usable.
   Otherwise it polls the cache for up to the request timeout, because another
   backend is fetching. If the fetch does not complete, the token is rejected.

Two fetches can overlap when a slow request outlives the refresh slot. An entry
records when its request started, and a response from an earlier request never
replaces a response from a later one. An invalid response from a forced refresh
removes the cached key set, so later connections fail closed instead of
authenticating with keys the endpoint no longer publishes.

When a token names an unknown key ID, the module asks for one forced refresh.
The same slot limits that refresh, so a stream of tokens with random key IDs
causes at most one request for each interval, for each issuer. A signature
failure with a known key ID never causes a refresh.

The cache is bounded by the configuration: one payload entry and one slot entry
for each issuer, plus one discovery entry for each issuer that uses discovery.
Removed issuers leave one payload entry and one slot entry each until the next
PostgreSQL restart. The module does not grow the cache per token or per
connection.

`jwks_cache_ttl` and `jwks_max_stale` make the failure policy explicit. With the
defaults, a key set is used without a request for 600 seconds, and it stays
usable for another 3600 seconds while the endpoint is down. After that period,
authentication fails. The module never accepts a token because a fetch failed,
and it never turns off signature verification.

## The PostgreSQL process model

PostgreSQL authenticates each connection in its own backend process. Each backend
loads the module library when it handles an OAuth connection, calls
`_PG_init`, and calls the validator. The library text is shared by the operating
system, but all global variables are private to the backend.

The cache is therefore not in the backend. It is a named dynamic shared memory
segment that the first backend creates and later backends attach to. The cache
entry points to a dynamic shared area that the creating backend pins, so the
segment survives the exit of that backend. The postmaster removes the segment at
shutdown.

Consequences:

- In the integration test, five connections after the first caused no JWKS
  request, and ten simultaneous connections against an empty cache caused one
  request. The request count does not grow with the number of backends.
- No background worker is needed. The first backend that needs keys fetches them.
- No `shared_preload_libraries` entry is needed. The module creates the segment
  on demand.
- A backend that is not in the middle of an authentication does nothing. There
  is no cache warmer and no periodic refresh.
- The shared memory layout is versioned by segment name and checked by a magic
  number, a layout version, and the entry size. A replaced library creates a new
  segment, and an old backend keeps its own. If a segment does not match the
  expected layout, the module rejects access with a message that asks for a
  restart instead of reading foreign memory.

## Configuration lifecycle

`pg_oidc_validator.issuers` and the other module settings have `SIGHUP` context.
The postmaster reads the new values, and each new backend inherits them. A
backend reads the whole array once for each authentication attempt, so it never
sees a partial update. A reload does not discard cached documents: a changed
JWKS URL makes the old entry unusable because the source no longer matches, and
the next attempt fetches the new document.

Reload has these effects:

| Change | Effect after reload |
| --- | --- |
| Add an issuer | New connections through its profile succeed. |
| Remove an issuer | New connections through its profile fail. Open sessions stay open. |
| Change an audience | Tokens without the new audience fail. |
| Change a JWKS URL | The next connection fetches the new document. |
| Change a profile | The set of issuers per rule changes. |
| Make the configuration invalid | Every OAuth connection is rejected and the reason is in the server log. |

An invalid array must not stop the server: PostgreSQL starts with an unknown
`pg_oidc_validator.*` setting even when the module is not loaded. The module
reports the parse error when it loads the value. `SHOW
pg_oidc_validator.issuers` returns the raw value, so `pg_ctl reload` does not
prove that the value is valid.

## Failure and recovery behavior

| Condition | Behavior |
| --- | --- |
| JWKS endpoint down, fresh cache | Authentication continues with the cached keys. |
| JWKS endpoint down, cache past `fresh_until` | One attempt per interval; cached keys stay usable until `usable_until`. |
| JWKS endpoint down, cache past `usable_until` | Authentication fails on all backends until the endpoint answers. |
| JWKS returns invalid JSON | The entry is removed and authentication fails. |
| JWKS returns no usable keys | The entry is removed and authentication fails. |
| New signing key appears | The first token with the new key ID triggers one refresh. A token in the throttle window fails and can be retried. |
| Cache refresh takes long | Other backends wait up to the request timeout, then fail. |
| Invalid configuration | All OAuth authentication fails with the reason in the log. |
| PostgreSQL restart | The cache is empty; one fetch for each issuer occurs. |

## Security analysis

**Cross-cluster impersonation.** An identity contains the local issuer name. A
token from `dev` with the subject of a production workload maps to
`dev:...`, not to `prod-eu:...`, so it needs its own `pg_ident.conf` entry. The
integration test covers both directions.

**Key substitution between issuers.** Keys are cached and checked for each
issuer, and a JWKS document is bound to the URL that produced it. A token that
claims issuer A and carries a key ID from issuer B fails with `no usable signing
key`.

**Algorithm confusion.** The new path accepts only asymmetric algorithms and
skips `oct` keys in a JWKS. A token that asks for `HS256` is rejected before the
key lookup. A token that asks for `ES256` with an RSA key ID finds no usable
key.

**Unsigned tokens.** `none` is not in the algorithm list, and the header
algorithm must match a key that the verifier accepts.

**Server-side request forgery.** Request destinations come only from
configuration. The token cannot add a URL. Redirects are disabled, and the
protocol allowlist is `https`, `file`, and `http` only when explicitly enabled.
An OIDC discovery document must name the configured issuer, and its `jwks_uri`
must use `https` (or `http` with the explicit opt-in). A discovery document
cannot point at a local file.

**Refresh amplification.** The refresh slot is global across backends and lasts
for `jwks_refresh_interval`. Random key IDs, invalid signatures, and a broken
endpoint cause at most one request for each issuer for each interval. A
signature failure with a known key does not cause a request at all.

**Role selection.** The module reports an identity and does not set
`authorized` because of the requested role. PostgreSQL applies
`pg_ident.conf`, so a valid token cannot select an arbitrary role. The module
also detects `delegate_ident_mapping` in `pg_hba.conf` and rejects the
connection: in that mode PostgreSQL skips the identity map, and a validator that
does not check roles would allow any role.

**Log injection and disclosure.** Tokens, authorization headers, and raw claim
values are never logged. Messages that contain claim values truncate them and
replace non-printable characters. Failures use `COMMERROR`, which stays in the
server log.

**Credential disclosure.** The token is not copied into the log or into shared
memory. Only JWKS documents are cached.

**Offline validation limits.** The module cannot detect a deleted ServiceAccount,
a deleted pod, or a revoked token before the token expires. Kubernetes
TokenReview would see those changes; this design does not contact the Kubernetes
API. This is the deliberate trade-off of offline validation. Use short token
lifetimes (the Kubernetes default is one hour) and standard PostgreSQL session
handling to limit the window. A token remains usable until `exp` even after its
ServiceAccount is deleted; a session that is already open is not affected by
token expiry or issuer removal.

**Transport.** PostgreSQL client connections may use TLS or plain TCP. The
module requires neither. JWKS retrieval always verifies HTTPS certificates, and
the module has no setting that disables verification. Use
`pg_oidc_validator.ca_bundle` for a private certificate authority.

## Compatibility with the previous release

- With an empty `pg_oidc_validator.issuers`, behavior is unchanged: one issuer
  from `pg_hba.conf`, OIDC discovery, `authn_field`, scope validation, and the
  Azure scope rules. This mode does not validate the audience, as before.
- Existing deployments that rely on a single issuer keep working without a
  configuration change.
- Multi-issuer mode does not apply `authn_field`, because a workload identity
  must come from `sub`.
- A rule with `delegate_ident_mapping` is now rejected in both modes. Before,
  the module accepted it and PostgreSQL skipped the identity map, which let any
  valid token connect as any role.
- The HTTP client now rejects URL schemes other than `http`, `https`, and
  `file`, follows no redirects, and limits response size. A single-issuer
  deployment that pointed at an unusual scheme must change its configuration.

## Testing

`test/unit` covers configuration parsing, JWKS parsing, key and algorithm
matching, and the claim rules, including all rejection cases in the
[configuration reference](../reference/configuration.md). The tests sign tokens
with local RSA and ECDSA keys; no network access is needed.

`test/integration` starts a real PostgreSQL 18 instance and a local HTTPS OIDC
provider that plays several clusters. It uses libpq's
`PQAUTHDATA_OAUTH_BEARER_TOKEN` hook to present pre-issued tokens, which is the
same interface that a PgBouncer implementation uses. It checks:

- Successful connections with two clusters in one rule and one cluster in
  another rule.
- Identity mapping, unauthorized role selection, and missing mapping.
- Audience, issuer, signature, algorithm, and expiry failures.
- Scope validation on a rule that requires it.
- TLS and plain TCP database connections.
- Five sequential and ten concurrent connections with one JWKS request.
- Expired cache entries: two lookups cause two fetches and do not block.
- Single-issuer mode with OIDC discovery, `sub` as the identity, and scope
  validation.
- Key rotation without a restart.
- Configuration reload and invalid configuration.

The test procedure for real projected ServiceAccount tokens is in
`test/integration/k8s/README.md`. It needs a local Kubernetes cluster and is not
part of the automated run.

## Alternatives considered

**Several `pg_hba.conf` lines.** Rejected: PostgreSQL stops at the first match.

**Issuer list in the `issuer` option.** Rejected: PostgreSQL sends the value to
clients as the OIDC discovery base, and libpq requires an `https://` URL. A
client would fail before it sends a token.

**An issuer name in the `issuer` option.** Same problem.

**Dynamic issuer discovery from the token.** Rejected: it would make the
`iss` claim a trust anchor.

**A separate JWKS service, Redis, or a background worker.** Rejected: the shared
memory cache meets the request-rate requirement without a new component.

**Kubernetes TokenReview.** Rejected: it needs credentials for every application
cluster and a network path to its API server.
