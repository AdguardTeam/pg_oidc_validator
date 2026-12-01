#include "jwk_verify.hpp"

#include <algorithm>
#include <array>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

#include "log_utils.hpp"

namespace {

std::string optional_string(const picojson::object& object, const char* field) {
  const auto it = object.find(field);

  if (it == object.end() || !it->second.is<std::string>()) {
    return {};
  }

  return it->second.get<std::string>();
}

std::string required_string(const picojson::object& object, const char* field, const std::string& kid) {
  const auto value = optional_string(object, field);

  if (value.empty()) {
    throw std::runtime_error("JWKS key is missing required field \"" + std::string(field) + "\" (kid: \"" + kid +
                             "\")");
  }

  return value;
}

bool has_verify_operation(const picojson::object& object) {
  const auto it = object.find("key_ops");

  if (it == object.end()) {
    return true;
  }

  if (!it->second.is<picojson::array>()) {
    return false;
  }

  const auto& operations = it->second.get<picojson::array>();

  return std::ranges::any_of(operations, [](const picojson::value& operation) {
    return operation.is<std::string>() && operation.get<std::string>() == "verify";
  });
}

void import_key(const picojson::object& object, const std::string& kid, const std::string& kty, signing_key& key) {
  try {
    if (kty == "RSA") {
      const std::string modulus = required_string(object, "n", kid);
      const std::string exponent = required_string(object, "e", kid);
      key.pem = jwt::helper::create_public_key_from_rsa_components(modulus, exponent);
      return;
    }

    const std::string crv = required_string(object, "crv", kid);
    const std::string x = required_string(object, "x", kid);
    const std::string y = required_string(object, "y", kid);
    key.crv = crv;
    key.pem = jwt::helper::create_public_key_from_ec_components(crv, x, y);
  } catch (const std::exception& ex) {
    throw std::runtime_error("invalid JWK for kid \"" + log_utils::sanitize(kid) + "\": " + ex.what());
  }
}

}  // namespace

bool is_supported_algorithm(std::string_view alg) {
  static constexpr std::array<std::string_view, 9> supported = {"RS256", "RS384", "RS512", "PS256", "PS384",
                                                                "PS512", "ES256", "ES384", "ES512"};

  return std::ranges::find(supported, alg) != supported.end();
}

std::vector<signing_key> parse_signing_keys(const picojson::value& jwks) {
  if (!jwks.is<picojson::object>()) {
    throw std::runtime_error("JWKS document is not a JSON object");
  }

  const auto& jwks_object = jwks.get<picojson::object>();
  const auto keys_it = jwks_object.find("keys");

  if (keys_it == jwks_object.end() || !keys_it->second.is<picojson::array>()) {
    throw std::runtime_error("JWKS document does not contain a \"keys\" array");
  }

  std::vector<signing_key> keys;
  const auto& key_array = keys_it->second.get<picojson::array>();
  keys.reserve(key_array.size());

  for (const auto& key_value : key_array) {
    if (!key_value.is<picojson::object>()) {
      throw std::runtime_error("JWKS document contains a key that is not a JSON object");
    }

    const auto& key_object = key_value.get<picojson::object>();
    const std::string kid = optional_string(key_object, "kid");
    const std::string kty = optional_string(key_object, "kty");
    const std::string use = optional_string(key_object, "use");

    if (!use.empty() && use != "sig") {
      continue;
    }

    if (!has_verify_operation(key_object)) {
      continue;
    }

    // Symmetric keys must never be imported: a JWKS that mixes an oct key with
    // RSA keys would otherwise enable an algorithm-confusion attack.
    if (kty != "RSA" && kty != "EC") {
      continue;
    }

    signing_key key;
    key.kid = kid;
    key.kty = kty;
    key.alg = optional_string(key_object, "alg");

    // A key that cannot be imported (for example an unsupported curve) must not
    // discard the keys that can. Fail only when nothing usable is left.
    try {
      import_key(key_object, kid, kty, key);
    } catch (const std::exception&) {
      continue;
    }

    keys.push_back(std::move(key));
  }

  if (keys.empty()) {
    throw std::runtime_error("JWKS document contains no usable signing keys");
  }

  return keys;
}

bool key_supports_algorithm(const signing_key& key, std::string_view token_alg) {
  if (!is_supported_algorithm(token_alg)) {
    return false;
  }

  // A key that declares an algorithm may only be used for that algorithm.
  if (!key.alg.empty() && key.alg != token_alg) {
    return false;
  }

  if (key.kty == "RSA") {
    return token_alg.starts_with("RS") || token_alg.starts_with("PS");
  }

  if (key.kty != "EC") {
    return false;
  }

  // RFC 7518 section 6.2.1 binds each ECDSA algorithm to one curve.
  return (token_alg == "ES256" && key.crv == "P-256") || (token_alg == "ES384" && key.crv == "P-384") ||
         (token_alg == "ES512" && key.crv == "P-521");
}

std::optional<jwt_verifier> make_verifier(const signing_key& key, std::string_view token_alg,
                                          size_t clock_skew_seconds) {
  if (!key_supports_algorithm(key, token_alg)) {
    return std::nullopt;
  }

  auto verifier = jwt::verify().leeway(clock_skew_seconds);

  if (key.kty == "RSA") {
    if (token_alg == "RS256") {
      return verifier.allow_algorithm(jwt::algorithm::rs256(key.pem));
    }
    if (token_alg == "RS384") {
      return verifier.allow_algorithm(jwt::algorithm::rs384(key.pem));
    }
    if (token_alg == "RS512") {
      return verifier.allow_algorithm(jwt::algorithm::rs512(key.pem));
    }
    if (token_alg == "PS256") {
      return verifier.allow_algorithm(jwt::algorithm::ps256(key.pem));
    }
    if (token_alg == "PS384") {
      return verifier.allow_algorithm(jwt::algorithm::ps384(key.pem));
    }

    return verifier.allow_algorithm(jwt::algorithm::ps512(key.pem));
  }

  if (token_alg == "ES256") {
    return verifier.allow_algorithm(jwt::algorithm::es256(key.pem));
  }
  if (token_alg == "ES384") {
    return verifier.allow_algorithm(jwt::algorithm::es384(key.pem));
  }

  return verifier.allow_algorithm(jwt::algorithm::es512(key.pem));
}
