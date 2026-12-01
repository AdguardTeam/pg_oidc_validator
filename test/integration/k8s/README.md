# Real projected ServiceAccount tokens

The automated integration test signs tokens locally. This procedure checks the
same configuration with real tokens from real clusters. It needs a local
Kubernetes cluster and is not part of the automated run.

## What it verifies

- Kubernetes publishes the token claims in the format that the module expects.
- The JWKS endpoint that Kubernetes serves verifies those tokens.
- The module builds the identity that `pg_ident.conf` must contain.

## Procedure

1. Create two clusters with different ServiceAccount issuers:

   ```bash
   kind create cluster --name oidc-a
   kind create cluster --name oidc-b
   ```

   `kind` configures each cluster with a unique issuer URL that points at its
   API server. The certificates of both clusters are self-signed, so copy the
   certificate authority of each cluster and configure
   `pg_oidc_validator.ca_bundle` for the database server.

2. Create a ServiceAccount and a pod that requests the audience:

   ```bash
   kubectl --context kind-oidc-a create namespace prod
   kubectl --context kind-oidc-a -n prod create serviceaccount dnsbackend-service
   kubectl --context kind-oidc-a -n prod run token-reader --image=busybox \
     --overrides='
   {"spec":{"serviceAccountName":"dnsbackend-service","containers":[{"name":"token-reader",
     "image":"busybox","command":["sh","-c","sleep 3600"],
     "volumeMounts":[{"name":"token","mountPath":"/token"}]}],
     "volumes":[{"name":"token","projected":{"sources":[{"serviceAccountToken":
     {"path":"token","audience":"agrd-postgres","expirationSeconds":3600}}]}}]}}'
   ```

3. Read the token and inspect its claims:

   ```bash
   kubectl --context kind-oidc-a -n prod exec token-reader -- cat /token/token > /tmp/a.jwt
   cut -d. -f2 /tmp/a.jwt | tr '_-' '/+' | base64 -d 2>/dev/null | jq .
   ```

   Confirm that `iss` equals the value of
   `kubectl --context kind-oidc-a get --raw /.well-known/openid-configuration | jq -r .issuer`,
   that `aud` contains `agrd-postgres`, and that `sub` is
   `system:serviceaccount:prod:dnsbackend-service`.

4. Configure the module with the issuer URL and the JWKS URL of that cluster.
   The API server serves the JWKS at `/openid/v1/jwks`. When the database
   server cannot reach the API server, copy the JWKS document and use a
   `file://` JWKS URL instead.

5. Repeat steps 2 and 3 in the second cluster. The namespace and ServiceAccount
   name must be the same. Only the `iss` claim differs.

6. Add both issuers with the same profile and connect with each token:

   ```bash
   ./oauth_conn_test "host=127.0.0.1 dbname=testdb user=dnsbackend_prod sslmode=disable \
     oauth_issuer=https://oidc-a.example oauth_client_id=ignored" \
     "SELECT current_user, system_user" "$(cat /tmp/a.jwt)"
   ```

   The identity must start with the local issuer name from the configuration.
   Two clusters with the same ServiceAccount name must produce two different
   identities, and only the matching `pg_ident.conf` entry must authorize each
   one.

7. Delete the pod and create it again. The token changes, but the identity must
   stay the same.

8. Delete the ServiceAccount and create it again. The token changes, and the
   identity stays the same, but the `kubernetes.io` ServiceAccount UID changes.
   Tokens that were issued before the deletion stay valid until `exp`.
