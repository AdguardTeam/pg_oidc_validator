#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "jwt_types.hpp"
#include "picojson_include.hpp"

// A JWK from a trusted issuer's JWK Set, reduced to the data needed to verify a
// signature. Symmetric keys are never imported.
struct signing_key {
  std::string kid;
  std::string kty;
  std::string crv;
  std::string alg;
  std::string pem;
};

// Only asymmetric signature algorithms are accepted. `none` and the HMAC family
// are deliberately absent.
bool is_supported_algorithm(std::string_view alg);

// Parses a JWKS document. Keys that cannot be used for token signatures are
// skipped; a structurally invalid document is an error.
std::vector<signing_key> parse_signing_keys(const picojson::value& jwks);

// True when the key may be used to verify a signature produced by token_alg.
bool key_supports_algorithm(const signing_key& key, std::string_view token_alg);

// Builds a verifier for one key and one token algorithm. Returns nullopt when the
// key cannot be used for that algorithm, which is not an error (a JWKS may hold
// keys for other algorithms, or an attacker may have chosen a mismatched alg).
std::optional<jwt_verifier> make_verifier(const signing_key& key, std::string_view token_alg,
                                          size_t clock_skew_seconds);
