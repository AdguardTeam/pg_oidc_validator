#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "issuer_config.hpp"
#include "jwk_verify.hpp"
#include "jwt_types.hpp"
#include "picojson_include.hpp"

// Raised when the token names a key ID that the cached JWK Set does not contain.
// The caller may refresh the issuer's keys once and retry.
class unknown_signing_key : public std::runtime_error {
 public:
  explicit unknown_signing_key(const std::string& message) : std::runtime_error(message) {}
};

struct workload_validation {
  std::string identity;  // "<issuer name>:<subject>"
  std::string issuer_name;
  std::string subject;
  picojson::object payload;
};

using signing_key_loader = std::function<std::vector<signing_key>(const issuer_config&)>;
// Returns the keys from a forced refresh, or nullopt when the refresh throttle
// does not allow one right now.
using signing_key_refresher = std::function<std::optional<std::vector<signing_key>>(const issuer_config&)>;

// Validates a workload bearer token against explicitly trusted issuers and
// returns the issuer-qualified identity. The unverified `iss` claim is used only
// to select one of `trusted_issuers`. Throws std::runtime_error (or
// unknown_signing_key) on any failure; messages never contain token contents.
workload_validation validate_workload_token(const std::vector<const issuer_config*>& trusted_issuers,
                                            const std::string& token, const signing_key_loader& load_keys,
                                            const signing_key_refresher& refresh_keys, long unix_time,
                                            long clock_skew_seconds);
