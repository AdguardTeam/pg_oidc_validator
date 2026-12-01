#!/usr/bin/env python3
"""JWKS and JWT helpers for the pg_oidc_validator integration tests.

Only the Python standard library and the openssl command line tool are used, so
the tests do not need a JWT or cryptography package.
"""

import argparse
import base64
import json
import subprocess
import sys
import time


def b64url(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode("ascii")


def rsa_public_numbers(key_path: str):
    modulus_text = subprocess.run(
        ["openssl", "rsa", "-in", key_path, "-noout", "-modulus"],
        check=True, capture_output=True, text=True).stdout
    modulus = [line.split("=", 1)[1].strip() for line in modulus_text.splitlines()
               if line.startswith("Modulus=")][0]

    text = subprocess.run(
        ["openssl", "rsa", "-in", key_path, "-noout", "-text"],
        check=True, capture_output=True, text=True).stdout
    exponent = [line.split(":", 1)[1].strip().split()[0] for line in text.splitlines()
                if line.strip().startswith("publicExponent")][0]

    n = bytes.fromhex(modulus)
    e = int(exponent).to_bytes((int(exponent).bit_length() + 7) // 8, "big")
    return b64url(n), b64url(e)


def generate_key(path: str) -> None:
    subprocess.run(
        ["openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048", "-out", path],
        check=True, capture_output=True)


def jwk(key_path: str, kid: str, alg: str = "RS256") -> dict:
    n, e = rsa_public_numbers(key_path)
    return {"kty": "RSA", "kid": kid, "alg": alg, "use": "sig", "n": n, "e": e}


def sign(key_path: str, data: bytes, algorithm: str) -> bytes:
    if algorithm != "RS256":
        raise SystemExit(f"unsupported test algorithm: {algorithm}")

    return subprocess.run(
        ["openssl", "dgst", "-sha256", "-sign", key_path],
        input=data, check=True, capture_output=True).stdout


def make_token(args) -> str:
    now = int(time.time())
    header = {"typ": "JWT", "alg": args.alg}

    if args.kid:
        header["kid"] = args.kid

    payload = {"iss": args.iss, "sub": args.sub}

    if args.aud:
        payload["aud"] = args.aud.split(",") if args.aud_array else args.aud

    payload["iat"] = now + args.iat_offset
    payload["exp"] = now + args.exp_offset

    if not args.no_kubernetes_claims:
        payload["kubernetes.io"] = {
            "namespace": args.namespace,
            "serviceaccount": {"name": args.service_account, "uid": args.service_account_uid},
            "pod": {"name": args.pod, "uid": args.pod_uid},
        }

    if args.extra:
        payload.update(json.loads(args.extra))

    if args.omit:
        for claim in args.omit.split(","):
            payload.pop(claim.strip(), None)

    header_b64 = b64url(json.dumps(header, separators=(",", ":")).encode())
    payload_b64 = b64url(json.dumps(payload, separators=(",", ":")).encode())
    signing_input = f"{header_b64}.{payload_b64}".encode()

    if args.alg == "none":
        return f"{header_b64}.{payload_b64}."

    signature = sign(args.key, signing_input, args.alg)
    return f"{header_b64}.{payload_b64}.{b64url(signature)}"


def main() -> int:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)

    genkey = sub.add_parser("genkey")
    genkey.add_argument("path")

    jwks = sub.add_parser("jwks")
    jwks.add_argument("path")
    jwks.add_argument("keys", nargs="+", help="KEY_PATH=KID")

    token = sub.add_parser("token")
    token.add_argument("--key", required=True)
    token.add_argument("--kid", default="")
    token.add_argument("--alg", default="RS256")
    token.add_argument("--iss", required=True)
    token.add_argument("--aud", default="agrd-postgres")
    token.add_argument("--aud-array", action="store_true")
    token.add_argument("--no-aud", action="store_true")
    token.add_argument("--sub", default="system:serviceaccount:prod:dnsbackend-service")
    token.add_argument("--iat-offset", type=int, default=-10)
    token.add_argument("--exp-offset", type=int, default=300)
    token.add_argument("--namespace", default="prod")
    token.add_argument("--service-account", default="dnsbackend-service")
    token.add_argument("--service-account-uid", default="example-serviceaccount-uid")
    token.add_argument("--pod", default="dnsbackend-service-pgbouncer-example")
    token.add_argument("--pod-uid", default="example-pod-uid")
    token.add_argument("--no-kubernetes-claims", action="store_true")
    token.add_argument("--extra", default="")
    token.add_argument("--omit", default="")

    args = parser.parse_args()

    if args.command == "genkey":
        generate_key(args.path)
        return 0

    if args.command == "jwks":
        keys = []

        for entry in args.keys:
            key_path, kid = entry.split("=", 1)
            keys.append(jwk(key_path, kid))

        with open(args.path, "w", encoding="utf-8") as handle:
            json.dump({"keys": keys}, handle)
        return 0

    if args.command == "token":
        if args.no_aud:
            args.aud = ""

        print(make_token(args))
        return 0

    raise SystemExit("unknown command")


if __name__ == "__main__":
    sys.exit(main())
