#pragma once

#include <jwt-cpp/jwt.h>

#include <ctime>
#include <map>
#include <string>

#include "fixtures.hpp"
#include "jwk_verify.hpp"
#include "picojson_include.hpp"

namespace testutil {

inline std::string base64url(const std::string& input) {
  static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

  std::string result;
  size_t i = 0;

  while (i + 3 <= input.size()) {
    const auto chunk = (static_cast<unsigned char>(input[i]) << 16) | (static_cast<unsigned char>(input[i + 1]) << 8) |
                       static_cast<unsigned char>(input[i + 2]);
    result += alphabet[(chunk >> 18) & 0x3f];
    result += alphabet[(chunk >> 12) & 0x3f];
    result += alphabet[(chunk >> 6) & 0x3f];
    result += alphabet[chunk & 0x3f];
    i += 3;
  }

  if (i + 1 == input.size()) {
    const auto chunk = static_cast<unsigned char>(input[i]) << 16;
    result += alphabet[(chunk >> 18) & 0x3f];
    result += alphabet[(chunk >> 12) & 0x3f];
  } else if (i + 2 == input.size()) {
    const auto chunk = (static_cast<unsigned char>(input[i]) << 16) | (static_cast<unsigned char>(input[i + 1]) << 8);
    result += alphabet[(chunk >> 18) & 0x3f];
    result += alphabet[(chunk >> 12) & 0x3f];
    result += alphabet[(chunk >> 6) & 0x3f];
  }

  return result;
}

inline std::string sign(const std::string& private_key_pem, const std::string& alg, const std::string& data) {
  std::error_code ec;
  std::string signature;

  if (alg == "RS256") {
    signature = jwt::algorithm::rs256("", private_key_pem).sign(data, ec);
  } else if (alg == "ES256") {
    signature = jwt::algorithm::es256("", private_key_pem).sign(data, ec);
  } else if (alg == "HS256") {
    signature = jwt::algorithm::hs256("secret").sign(data, ec);
  } else {
    throw std::runtime_error("unsupported test signing algorithm");
  }

  if (ec) {
    throw std::runtime_error("test signing failed: " + ec.message());
  }

  return signature;
}

struct token_options {
  std::string alg = "RS256";
  std::string kid = "key-a";
  std::string private_key_pem = rsa_key_a_pem;
  std::string issuer = "https://oidc.prod-eu.example.internal";
  std::string audience = "agrd-postgres";
  std::string subject = "system:serviceaccount:prod:dnsbackend-service";
  double issued_at = static_cast<double>(std::time(nullptr)) - 10;
  double expires_at = static_cast<double>(std::time(nullptr)) + 300;
  bool include_kid = true;
  bool include_iat = true;
  bool include_exp = true;
  bool include_aud = true;
  bool include_kube_claims = true;
  std::string kube_namespace = "prod";
  std::string kube_service_account = "dnsbackend-service";
  bool string_audience = true;
  std::map<std::string, std::string> extra_claims;
  std::string raw_header;   // overrides the generated header entirely
  std::string raw_payload;  // overrides the generated payload entirely
};

inline picojson::object default_payload(const token_options& options) {
  picojson::object payload;
  payload["iss"] = picojson::value(options.issuer);
  payload["sub"] = picojson::value(options.subject);

  if (options.include_aud) {
    if (options.string_audience) {
      payload["aud"] = picojson::value(options.audience);
    } else {
      picojson::array audiences;
      audiences.emplace_back(options.audience);
      audiences.emplace_back("kubernetes-api");
      payload["aud"] = picojson::value(audiences);
    }
  }

  if (options.include_iat) {
    payload["iat"] = picojson::value(options.issued_at);
  }

  if (options.include_exp) {
    payload["exp"] = picojson::value(options.expires_at);
  }

  for (const auto& [name, value] : options.extra_claims) {
    payload[name] = picojson::value(value);
  }

  if (options.include_kube_claims) {
    picojson::object service_account;
    service_account["name"] = picojson::value(options.kube_service_account);
    service_account["uid"] = picojson::value(std::string("example-serviceaccount-uid"));

    picojson::object kubernetes;
    kubernetes["namespace"] = picojson::value(options.kube_namespace);
    kubernetes["serviceaccount"] = picojson::value(service_account);

    picojson::object pod;
    pod["name"] = picojson::value(std::string("dnsbackend-service-pgbouncer-example"));
    pod["uid"] = picojson::value(std::string("example-pod-uid"));
    kubernetes["pod"] = picojson::value(pod);

    payload["kubernetes.io"] = picojson::value(kubernetes);
  }

  return payload;
}

inline std::string make_token(const token_options& options) {
  std::string header = options.raw_header;

  if (header.empty()) {
    header = R"({"typ":"JWT","alg":")" + options.alg + "\"";

    if (options.include_kid) {
      header += R"(,"kid":")" + options.kid + "\"";
    }

    header += "}";
  }

  const std::string payload =
      options.raw_payload.empty() ? picojson::value(default_payload(options)).serialize() : options.raw_payload;

  const std::string signing_input = base64url(header) + "." + base64url(payload);

  if (options.alg == "none") {
    return signing_input + ".";
  }

  return signing_input + "." + base64url(sign(options.private_key_pem, options.alg, signing_input));
}

inline std::vector<signing_key> fixture_keys() {
  const picojson::value jwks = [](const char* text) {
    picojson::value parsed;
    const std::string error = picojson::parse(parsed, text);

    if (!error.empty()) {
      throw std::runtime_error("invalid test JWKS fixture: " + error);
    }

    return parsed;
  }(jwks_json);

  return parse_signing_keys(jwks);
}

}  // namespace testutil
