# syntax=docker/dockerfile:1
#
# Test-only image for the in-cluster mock OIDC provider. The provider serves
# plain HTTP so that the test needs no certificate in the PostgreSQL image.
FROM debian:bookworm-slim

RUN set -eux; \
    apt-get update; \
    apt-get install -y --no-install-recommends ca-certificates python3 python3-jwt python3-cryptography; \
    rm -rf /var/lib/apt/lists/*

COPY mock_oidc.py /opt/mock_oidc.py

EXPOSE 8080
ENTRYPOINT ["python3", "/opt/mock_oidc.py", "--http", "--port", "8080", "--bind", "0.0.0.0", "--public-host", "mock-oidc.default.svc.cluster.local"]
