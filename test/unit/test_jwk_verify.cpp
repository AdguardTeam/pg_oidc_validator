#include "jwk_verify.hpp"

#include <string>

#include "test_framework.hpp"
#include "token_helpers.hpp"

namespace {

picojson::value parse_json(const char* text) {
  picojson::value parsed;
  const std::string error = picojson::parse(parsed, text);

  if (!error.empty()) {
    throw std::runtime_error(error);
  }

  return parsed;
}

}  // namespace

TEST(parses_jwks_fixtures) {
  const auto keys = testutil::fixture_keys();

  CHECK_EQ(keys.size(), static_cast<size_t>(3));
  CHECK_EQ(keys[0].kid, std::string("key-a"));
  CHECK_EQ(keys[0].kty, std::string("RSA"));
  CHECK(!keys[0].pem.empty());
  CHECK_EQ(keys[0].alg, std::string("RS256"));
  CHECK_EQ(keys[2].kty, std::string("EC"));
  CHECK_EQ(keys[2].crv, std::string("P-256"));
}

TEST(skips_keys_that_cannot_sign_tokens) {
  CHECK_THROWS_WITH(parse_signing_keys(parse_json(
                        R"JSON({"keys":[{"kty":"oct","kid":"symmetric","k":"c2VjcmV0"}]})JSON")),
                    "no usable signing keys");
  CHECK_THROWS_WITH(parse_signing_keys(parse_json(
                        R"JSON({"keys":[{"kty":"RSA","kid":"enc","use":"enc","n":"AQAB","e":"AQAB"}]})JSON")),
                    "no usable signing keys");
  CHECK_THROWS_WITH(parse_signing_keys(parse_json(
                        R"JSON({"keys":[{"kty":"RSA","kid":"ops","key_ops":["encrypt"],"n":"AQAB","e":"AQAB"}]})JSON")),
                    "no usable signing keys");
}

TEST(rejects_malformed_jwks_documents) {
  CHECK_THROWS_WITH(parse_signing_keys(parse_json("[]")), "not a JSON object");
  CHECK_THROWS_WITH(parse_signing_keys(parse_json(R"JSON({"keys":{}})JSON")), "does not contain a \"keys\" array");
  CHECK_THROWS_WITH(parse_signing_keys(parse_json(R"JSON({"keys":[{"kty":"RSA","kid":"broken"}]})JSON")),
                    "missing required field \"n\"");
  CHECK_THROWS_WITH(parse_signing_keys(parse_json(R"JSON({"keys":[{"kty":"EC","kid":"broken","crv":"P-256"}]})JSON")),
                    "missing required field \"x\"");
}

TEST(knows_supported_algorithms) {
  CHECK(is_supported_algorithm("RS256"));
  CHECK(is_supported_algorithm("PS512"));
  CHECK(is_supported_algorithm("ES256"));
  CHECK(!is_supported_algorithm("HS256"));
  CHECK(!is_supported_algorithm("none"));
  CHECK(!is_supported_algorithm(""));
  CHECK(!is_supported_algorithm("ES256K"));
}

TEST(matches_keys_to_algorithms) {
  const auto keys = testutil::fixture_keys();
  const auto& rsa = keys[0];
  const auto& ec = keys[2];

  CHECK(key_supports_algorithm(rsa, "RS256"));
  CHECK(!key_supports_algorithm(rsa, "PS256"));  // key declares alg RS256
  CHECK(!key_supports_algorithm(rsa, "ES256"));
  CHECK(!key_supports_algorithm(rsa, "HS256"));
  CHECK(!key_supports_algorithm(rsa, "RS384"));  // key declares alg RS256

  CHECK(key_supports_algorithm(ec, "ES256"));
  CHECK(!key_supports_algorithm(ec, "ES384"));  // wrong curve

  CHECK(make_verifier(rsa, "RS256", 30).has_value());
  CHECK(!make_verifier(rsa, "ES256", 30).has_value());
  CHECK(!make_verifier(ec, "RS512", 30).has_value());
}
