# Tests

This directory has three test suites:

| Suite | Scope | Command |
| --- | --- | --- |
| `unit` | Configuration, JWKS, and claim validation without a server | `make -C unit check` |
| `integration` | Multi-issuer authentication against PostgreSQL 18 with pre-issued tokens | `integration/run.sh` |
| `integration/artifact.sh` | OIDC, caching and rotation checks for a packaged archive | `integration/artifact.sh` |
| `spec` | Device flow through Keycloak, documented below | `bundle exec rspec` |

The `unit` and `integration` suites cover the workload identity path. The
`integration` script builds and installs the module, starts a local HTTPS OIDC
provider that plays several clusters, and runs 32 checks. It needs PostgreSQL 18
server and client binaries, `python3`, `openssl`, and `curl`.

# OAuth Device Flow Test

End-to-end test for pg_oidc_validator using Keycloak.

The browserless suite in [integration](integration/README.md) is the primary
test path. This suite keeps the original upstream device-flow coverage.

## Prerequisites

- PostgreSQL 18 with pg_oidc_validator installed
- `libpq-oauth` for the `psql` OAuth client
- Podman or Docker (Podman is preferred and automatically detected; Docker is used as fallback)
- Ruby with bundler
- Chrome/Chromium with chromedriver

Set `KEYCLOAK_IMAGE` to pin the Keycloak image. The default is
`quay.io/keycloak/keycloak:latest`.

## Setup

```bash
bundle install

# Trust the test SSL certificate (required for psql OAuth)
sudo cp keys/crt.pem /usr/local/share/ca-certificates/keycloak-test.crt
sudo update-ca-certificates
```

## Usage

```bash
# Run all tests
PGBIN=/path/to/postgres/bin bundle exec rspec

# Run specific test or with options
PGBIN=/path/to/postgres/bin bundle exec rspec spec/oauth_device_flow_spec.rb
bundle exec rspec --format documentation
```

## What it does

This is currently only a basic successful login test.

1. Sets up fresh PostgreSQL cluster with OAuth configuration
2. Starts Keycloak with pre-configured realm
3. Initiates psql OAuth device flow connection
4. Automatically completes authentication using Selenium
5. Verifies connection works

Auto-cleanup on exit.
