#!/usr/bin/env python3
"""Minimal OIDC provider for integration tests.

Serves four issuers over TLS on one port:

    /a  primary issuer (RSA and EC keys)
    /b  second issuer for multi-issuer tests
    /c  issuer with an empty-scope HBA entry
    /d  issuer used for JWKS caching and rotation tests

Each issuer exposes the discovery document, a JWKS endpoint and a test-only
/mint endpoint that signs a token with the requested claims. /admin endpoints
control rotation, Cache-Control headers and request counters.

This server is a test double. It is not part of the shipped module.
"""
import argparse
import base64
import json
import ssl
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import jwt
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa

ISSUER_NAMES = ("a", "b", "c", "d")


def b64u(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode("ascii")


def b64u_int(value: int, size: int | None = None) -> str:
    if size is None:
        size = max(1, (value.bit_length() + 7) // 8)
    return b64u(value.to_bytes(size, "big"))


def private_pem(key) -> bytes:
    return key.private_bytes(
        serialization.Encoding.PEM,
        serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption(),
    )


class Key:
    def __init__(self, kid: str, alg: str, key):
        self.kid = kid
        self.alg = alg
        self.key = key
        self.pem = private_pem(key)

    def public_jwk(self) -> dict:
        public = self.key.public_key()
        if self.alg == "RS256":
            numbers = public.public_numbers()
            return {
                "kty": "RSA",
                "use": "sig",
                "alg": "RS256",
                "kid": self.kid,
                "n": b64u_int(numbers.n),
                "e": b64u_int(numbers.e),
            }
        numbers = public.public_numbers()
        size = (public.curve.key_size + 7) // 8
        return {
            "kty": "EC",
            "use": "sig",
            "alg": "ES256",
            "kid": self.kid,
            "crv": "P-256",
            "x": b64u_int(numbers.x, size),
            "y": b64u_int(numbers.y, size),
        }


class Issuer:
    def __init__(self, name: str, base_url: str, max_age: int):
        self.name = name
        self.base_url = base_url
        self.max_age = max_age
        self.cache_control = None
        self.lock = threading.Lock()
        self.generation = 0
        self.keys: dict[str, Key] = {}
        self.active: dict[str, str] = {}
        self._rotate_locked(keep_old=False)

    def _rotate_locked(self, keep_old: bool) -> None:
        self.generation += 1
        generation = self.generation
        rsa_key = Key(f"{self.name}-rsa-{generation}", "RS256", rsa.generate_private_key(public_exponent=65537, key_size=2048))
        ec_key = Key(f"{self.name}-ec-{generation}", "ES256", ec.generate_private_key(ec.SECP256R1()))

        if not keep_old:
            self.keys = {}
        self.keys[rsa_key.kid] = rsa_key
        self.keys[ec_key.kid] = ec_key
        self.active = {"RS256": rsa_key.kid, "ES256": ec_key.kid}

        if len(self.keys) > 8:
            for kid in list(self.keys)[:-8]:
                del self.keys[kid]

    def rotate(self) -> None:
        with self.lock:
            self._rotate_locked(keep_old=True)

    def jwks(self) -> dict:
        with self.lock:
            return {"keys": [key.public_jwk() for key in self.keys.values()]}

    def active_kid(self, alg: str) -> str:
        with self.lock:
            return self.active[alg]

    def key(self, kid: str) -> Key:
        with self.lock:
            return self.keys[kid]


class Provider:
    def __init__(self, base_https: str, max_age: int):
        self.lock = threading.Lock()
        self.counts: dict[str, int] = {}
        self.issuers = {
            name: Issuer(name, f"{base_https}/{name}", max_age) for name in ISSUER_NAMES
        }

    def count(self, path: str) -> None:
        with self.lock:
            self.counts[path] = self.counts.get(path, 0) + 1

    def stats(self) -> dict:
        with self.lock:
            return {"counts": dict(self.counts)}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    provider: Provider = None  # type: ignore[assignment]

    def log_message(self, fmt, *args):  # silence request log
        pass

    def _send(self, status: int, body: bytes, content_type: str, cache_control: str | None = None):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        if cache_control:
            self.send_header("Cache-Control", cache_control)
        self.end_headers()
        self.wfile.write(body)

    def _json(self, value, status: int = 200, cache_control: str | None = None):
        self._send(status, json.dumps(value).encode(), "application/json", cache_control)

    def _error(self, status: int, message: str):
        self._json({"error": message}, status=status)

    def do_GET(self):  # noqa: N802
        parsed = urllib.parse.urlsplit(self.path)
        path = parsed.path
        query = urllib.parse.parse_qs(parsed.query)

        try:
            if path.startswith("/admin/"):
                return self.handle_admin(path, query)
            return self.handle_issuer(path, query)
        except Exception as exc:  # noqa: BLE001 - surface test-harness errors
            return self._error(500, f"{type(exc).__name__}: {exc}")

    def handle_admin(self, path: str, query: dict) -> None:
        if path == "/admin/stats":
            return self._json(self.provider.stats())

        issuer_name = query.get("issuer", [""])[0]
        if path == "/admin/keys":
            issuer = self.provider.issuers.get(issuer_name)
            if issuer is None:
                return self._error(404, "unknown issuer")
            with issuer.lock:
                return self._json({"active": dict(issuer.active), "kids": list(issuer.keys)})

        if path == "/admin/rotate":
            issuer = self.provider.issuers.get(issuer_name)
            if issuer is None:
                return self._error(404, "unknown issuer")
            issuer.rotate()
            with issuer.lock:
                return self._json({"active": dict(issuer.active)})

        if path == "/admin/cache_control":
            issuer = self.provider.issuers.get(issuer_name)
            if issuer is None:
                return self._error(404, "unknown issuer")
            value = query.get("value", [""])[0]
            issuer.cache_control = value or None
            return self._json({"cache_control": issuer.cache_control})

        if path == "/admin/max_age":
            issuer = self.provider.issuers.get(issuer_name)
            if issuer is None:
                return self._error(404, "unknown issuer")
            issuer.max_age = int(query.get("seconds", ["60"])[0])
            return self._json({"max_age": issuer.max_age})

        return self._error(404, "unknown admin endpoint")

    def handle_issuer(self, path: str, query: dict) -> None:
        parts = path.strip("/").split("/")
        if len(parts) < 2:
            return self._error(404, "not found")

        issuer = self.provider.issuers.get(parts[0])
        if issuer is None:
            return self._error(404, "unknown issuer")
        endpoint = "/".join(parts[1:])

        if endpoint == ".well-known/openid-configuration":
            self.provider.count(path)
            return self._json(
                {
                    "issuer": issuer.base_url,
                    "jwks_uri": f"{issuer.base_url}/jwks",
                    "authorization_endpoint": f"{issuer.base_url}/authorize",
                    "token_endpoint": f"{issuer.base_url}/token",
                    "response_types_supported": ["code"],
                    "subject_types_supported": ["public"],
                    "id_token_signing_alg_values_supported": ["RS256", "ES256"],
                },
                cache_control="max-age=60",
            )

        if endpoint == "jwks":
            self.provider.count(path)
            return self._json(issuer.jwks(), cache_control=issuer.cache_control or f"max-age={issuer.max_age}")

        if endpoint == "mint":
            self.provider.count(path)
            return self.mint(issuer, query)

        return self._error(404, "not found")

    def mint(self, issuer: Issuer, query: dict) -> None:
        alg = query.get("alg", ["RS256"])[0]
        if alg not in ("RS256", "ES256"):
            return self._error(400, "unsupported alg")

        kid = query.get("kid", [issuer.active_kid(alg)])[0]
        now = int(time.time())
        claims = {
            "iss": query.get("iss", [issuer.base_url])[0],
            "sub": query.get("sub", ["test-subject"])[0],
            "iat": now,
            "exp": now + int(query.get("exp_offset", ["300"])[0]),
        }
        if query.get("include_email", ["1"])[0] != "0":
            claims["email"] = query.get("email", ["user@example.com"])[0]
        if "aud" in query:
            claims["aud"] = query["aud"][0]
        if query.get("include_scope", ["1"])[0] == "1" and "scope" in query:
            claims["scope"] = query["scope"][0]
        if "scp" in query:
            claims["scp"] = [part for part in query["scp"][0].split(",") if part]

        signing_key = issuer.key(kid)
        if signing_key is None:
            return self._error(400, f"unknown kid {kid}")
        if query.get("bad_sig", ["0"])[0] == "1":
            signing_key = Key(kid, alg, rsa.generate_private_key(public_exponent=65537, key_size=2048))

        token = jwt.encode(claims, signing_key.pem, algorithm=alg, headers={"kid": kid})
        self._send(200, token.encode(), "text/plain", "no-store")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=9443)
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--public-host", default=None)
    parser.add_argument("--cert")
    parser.add_argument("--key")
    parser.add_argument("--http", action="store_true", help="serve plain HTTP for in-cluster tests")
    parser.add_argument("--max-age", type=int, default=60)
    args = parser.parse_args()

    if not args.http and (not args.cert or not args.key):
        parser.error("--cert and --key are required unless --http is set")

    scheme = "http" if args.http else "https"
    base = f"{scheme}://{args.public_host or args.bind}:{args.port}"
    Handler.provider = Provider(base, args.max_age)

    server = ThreadingHTTPServer((args.bind, args.port), Handler)
    server.daemon_threads = True
    if not args.http:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(args.cert, args.key)
        server.socket = context.wrap_socket(server.socket, server_side=True)

    print(f"mock OIDC provider listening on {base}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
