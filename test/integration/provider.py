#!/usr/bin/env python3
"""Minimal HTTPS OIDC/JWKS provider for integration tests.

Serves one independent issuer per path prefix, so a single process can play the
role of several Kubernetes clusters:

  GET /issuers/<name>/.well-known/openid-configuration
  GET /issuers/<name>/jwks
  GET /stats                       request counters (JSON)

JWKS documents are read from disk on every request, which lets a test rotate
signing keys by rewriting a file. Every JWKS request is counted so tests can
assert how often PostgreSQL actually contacted the provider.
"""

import argparse
import json
import os
import ssl
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

STATE = {"counts": {}, "lock": threading.Lock()}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    jwks_dir = "."
    base_url = ""

    def log_message(self, fmt, *args):
        if os.environ.get("PROVIDER_VERBOSE"):
            super().log_message(fmt, *args)

    def do_GET(self):  # noqa: N802 (http.server API)
        if self.path == "/stats":
            with STATE["lock"]:
                self.reply_json(STATE["counts"])
            return

        parts = self.path.strip("/").split("/")

        if len(parts) < 3 or parts[0] != "issuers":
            self.send_error(404)
            return

        issuer = parts[1]

        if parts[2:] == [".well-known", "openid-configuration"]:
            self.reply_json({
                "issuer": f"{self.base_url}/issuers/{issuer}",
                "jwks_uri": f"{self.base_url}/issuers/{issuer}/jwks",
            })
            return

        if parts[2:] == ["jwks"]:
            path = os.path.join(self.jwks_dir, f"{issuer}.json")

            if not os.path.exists(path):
                self.send_error(404)
                return

            with STATE["lock"]:
                STATE["counts"][issuer] = STATE["counts"].get(issuer, 0) + 1
                with open(os.path.join(self.jwks_dir, "requests.log"), "a", encoding="utf-8") as log:
                    log.write(f"{issuer}\n")

            with open(path, "rb") as handle:
                body = handle.read()

            self.reply_bytes(body)
            return

        self.send_error(404)

    def reply_json(self, value):
        self.reply_bytes(json.dumps(value).encode())

    def reply_bytes(self, body):
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        # No Cache-Control on purpose: the validator must apply its own policy.
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--cert", required=True)
    parser.add_argument("--key", required=True)
    parser.add_argument("--jwks-dir", required=True)
    args = parser.parse_args()

    Handler.jwks_dir = args.jwks_dir
    Handler.base_url = f"https://localhost:{args.port}"

    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(args.cert, args.key)
    server.socket = context.wrap_socket(server.socket, server_side=True)

    print(f"provider listening on {Handler.base_url}", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
