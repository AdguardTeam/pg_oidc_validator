#include "workload_auth.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "log_utils.hpp"

namespace {

constexpr std::size_t max_token_length = std::size_t{16} * 1024;
constexpr std::size_t max_subject_length = 512;
constexpr std::size_t max_issuer_name_length = 64;
constexpr std::size_t max_identity_claim_count = 4;
// The composed identity is the issuer name, a separator, and at most four
// 512-character claim values joined by separators. Without this headroom an
// identity whose individual claims were accepted could still be rejected.
constexpr std::size_t max_identity_length =
    max_issuer_name_length + 1 + max_identity_claim_count * max_subject_length + (max_identity_claim_count - 1);
constexpr std::size_t max_service_account_part_length = 253;
constexpr unsigned char first_printable_ascii = log_utils::first_printable_ascii;
constexpr unsigned char last_printable_ascii = log_utils::last_printable_ascii;
constexpr std::string_view service_account_prefix = "system:serviceaccount:";
// jwt-cpp converts every time claim to std::chrono::system_clock::time_point.
// The clock duration is narrower than time_t on common platforms: a signed
// 64-bit nanosecond clock ends in 2262. Bound claims to the clock range and
// leave room for the leeway arithmetic in the verifier. The year 1..9999
// calendar range is the outer limit.
constexpr long long system_clock_seconds =
    std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::duration::max()).count();
constexpr double time_claim_margin = 3600.0;
constexpr double earliest_claim_time =
    std::max(-62135596800.0, -static_cast<double>(system_clock_seconds) + time_claim_margin);
constexpr double latest_claim_time =
    std::min(253402300799.0, static_cast<double>(system_clock_seconds) - time_claim_margin);

struct service_account_subject {
  std::string ns;
  std::string name;
};

bool is_printable_ascii(std::string_view value) {
  return std::ranges::all_of(value,
                             [](unsigned char c) { return c > first_printable_ascii && c <= last_printable_ascii; });
}

// Configured claim values are documented as printable ASCII, which includes
// the space. The historical subject check above stays stricter because a
// Kubernetes ServiceAccount subject never contains one.
bool is_printable_claim_value(std::string_view value) {
  return std::ranges::all_of(value,
                             [](unsigned char c) { return c >= first_printable_ascii && c <= last_printable_ascii; });
}

// Token-controlled strings end up in server log lines.
std::string log_value(std::string_view value) { return log_utils::sanitize(value); }

bool is_identifier_char(unsigned char c) { return std::isalnum(c) != 0 || c == '.' || c == '_' || c == '-'; }

// Parses "system:serviceaccount:<namespace>:<name>" strictly. Anything else is
// not a Kubernetes ServiceAccount subject.
std::optional<service_account_subject> parse_service_account_subject(std::string_view subject) {
  if (!subject.starts_with(service_account_prefix)) {
    return std::nullopt;
  }

  const std::string_view rest = subject.substr(service_account_prefix.length());
  const auto separator = rest.find(':');

  if (separator == std::string_view::npos) {
    return std::nullopt;
  }

  const std::string_view ns = rest.substr(0, separator);
  const std::string_view name = rest.substr(separator + 1);

  if (ns.empty() || name.empty() || name.find(':') != std::string_view::npos) {
    return std::nullopt;
  }

  for (const auto* part : {&ns, &name}) {
    if (part->length() > max_service_account_part_length || !std::ranges::all_of(*part, is_identifier_char)) {
      return std::nullopt;
    }
  }

  return service_account_subject{.ns = std::string(ns), .name = std::string(name)};
}

std::optional<double> number_claim(const picojson::object& payload, const char* name) {
  const auto it = payload.find(name);

  if (it == payload.end() || !it->second.is<double>()) {
    return std::nullopt;
  }

  return it->second.get<double>();
}

std::optional<std::string> string_claim(const picojson::object& payload, const char* name) {
  const auto it = payload.find(name);

  if (it == payload.end() || !it->second.is<std::string>()) {
    return std::nullopt;
  }

  return it->second.get<std::string>();
}

// The JWT audience claim may be a single string or an array of strings.
std::vector<std::string> audience_claim(const picojson::object& payload) {
  const auto it = payload.find("aud");

  if (it == payload.end()) {
    return {};
  }

  if (it->second.is<std::string>()) {
    return {it->second.get<std::string>()};
  }

  if (!it->second.is<picojson::array>()) {
    return {};
  }

  std::vector<std::string> audiences;

  for (const auto& entry : it->second.get<picojson::array>()) {
    if (!entry.is<std::string>()) {
      return {};
    }

    audiences.push_back(entry.get<std::string>());
  }

  return audiences;
}

std::string join(const std::vector<std::string>& values) {
  std::string result;

  for (const auto& value : values) {
    if (!result.empty()) {
      result += ", ";
    }

    result += value;
  }

  return result;
}

decoded_jwt_t decode_or_throw(const std::string& token) {
  try {
    return jwt::decode(token);
  } catch (const std::exception&) {
    throw std::runtime_error("bearer token is not a well-formed JWT");
  }
}

std::string algorithm_or_throw(const decoded_jwt_t& decoded) {
  std::string token_alg;

  try {
    token_alg = decoded.get_header_claim("alg").as_string();
  } catch (const std::exception&) {
    throw std::runtime_error("bearer token has no algorithm (alg) header");
  }

  if (!is_supported_algorithm(token_alg)) {
    throw std::runtime_error("unsupported JWT algorithm \"" + log_value(token_alg) + "\"");
  }

  return token_alg;
}

void validate_temporal_claims(const picojson::object& payload, double now, double skew) {
  const auto expires_at = number_claim(payload, "exp");

  if (!expires_at.has_value()) {
    throw std::runtime_error("token has no expiration (exp) claim");
  }

  const auto issued_at = number_claim(payload, "iat");

  if (!issued_at.has_value()) {
    throw std::runtime_error("token has no issued-at (iat) claim");
  }

  const auto not_before = number_claim(payload, "nbf");

  const auto in_range = [](double value) { return value >= earliest_claim_time && value <= latest_claim_time; };

  if (!std::isfinite(*expires_at) || !std::isfinite(*issued_at) ||
      (not_before.has_value() && !std::isfinite(*not_before))) {
    throw std::runtime_error("token has a non-finite time claim");
  }

  if (!in_range(*expires_at) || !in_range(*issued_at) || (not_before.has_value() && !in_range(*not_before))) {
    throw std::runtime_error("token has a time claim outside the supported range");
  }

  if (now > *expires_at + skew) {
    throw std::runtime_error("token has expired");
  }

  if (now < *issued_at - skew) {
    throw std::runtime_error("token was issued in the future");
  }

  if (not_before.has_value() && now < *not_before - skew) {
    throw std::runtime_error("token is not valid yet (nbf)");
  }

  if (*expires_at <= *issued_at) {
    throw std::runtime_error("token lifetime is invalid (exp is not after iat)");
  }
}

void validate_audience(const picojson::object& payload, const issuer_config& issuer) {
  const std::vector<std::string> token_audiences = audience_claim(payload);

  if (token_audiences.empty()) {
    throw std::runtime_error("token has no usable audience (aud) claim");
  }

  const bool allowed = std::ranges::any_of(token_audiences, [&](const std::string& audience) {
    return std::ranges::find(issuer.audiences, audience) != issuer.audiences.end();
  });

  if (allowed) {
    return;
  }

  std::vector<std::string> logged_audiences;
  logged_audiences.reserve(token_audiences.size());

  for (const auto& audience : token_audiences) {
    logged_audiences.push_back(log_value(audience));
  }

  throw std::runtime_error("token audience [" + join(logged_audiences) + "] is not allowed for issuer \"" +
                           issuer.name + "\" (allowed: " + join(issuer.audiences) + ")");
}

// Projected ServiceAccount tokens carry a "kubernetes.io" object. When it is
// present, the subject must agree with it, so that the identity cannot be
// derived from two contradictory sources.
void validate_kubernetes_claims(const picojson::object& payload,
                                const std::optional<service_account_subject>& service_account, bool required) {
  const auto it = payload.find("kubernetes.io");

  if (it == payload.end()) {
    if (required) {
      throw std::runtime_error(
          "token has no kubernetes.io claim but the issuer requires a Kubernetes workload "
          "identity");
    }

    return;
  }

  if (!it->second.is<picojson::object>()) {
    throw std::runtime_error("token has a malformed kubernetes.io claim");
  }

  const auto& kubernetes = it->second.get<picojson::object>();
  const auto ns = string_claim(kubernetes, "namespace");
  const auto service_account_it = kubernetes.find("serviceaccount");

  if (!ns.has_value() || ns->empty()) {
    throw std::runtime_error("token has a malformed kubernetes.io claim (namespace)");
  }

  if (service_account_it == kubernetes.end() || !service_account_it->second.is<picojson::object>()) {
    throw std::runtime_error("token has a malformed kubernetes.io claim (serviceaccount)");
  }

  const auto& service_account_object = service_account_it->second.get<picojson::object>();
  const auto name = string_claim(service_account_object, "name");

  if (!name.has_value() || name->empty()) {
    throw std::runtime_error("token has a malformed kubernetes.io claim (serviceaccount.name)");
  }

  if (!service_account.has_value()) {
    throw std::runtime_error("token subject is not a ServiceAccount subject but kubernetes.io claims are present");
  }

  if (service_account->ns != *ns || service_account->name != *name) {
    throw std::runtime_error("token subject does not match the kubernetes.io claims");
  }

  const auto uid = string_claim(service_account_object, "uid");

  if (uid.has_value() && !is_printable_ascii(*uid)) {
    throw std::runtime_error("token has a malformed kubernetes.io claim (serviceaccount.uid)");
  }
}

const issuer_config* select_issuer(const std::vector<const issuer_config*>& trusted_issuers,
                                   const picojson::object& payload) {
  const auto issuer_name = string_claim(payload, "iss");

  if (!issuer_name.has_value() || issuer_name->empty()) {
    throw std::runtime_error("token has no issuer (iss) claim");
  }

  for (const auto* candidate : trusted_issuers) {
    if (candidate->issuer == *issuer_name) {
      return candidate;
    }
  }

  std::string trusted_issuers_text;

  for (const auto* candidate : trusted_issuers) {
    if (!trusted_issuers_text.empty()) {
      trusted_issuers_text += ", ";
    }

    trusted_issuers_text += candidate->issuer;
  }

  throw std::runtime_error("token issuer \"" + log_value(*issuer_name) +
                           "\" is not trusted by this authentication rule (trusted: " + trusted_issuers_text + ")");
}

signing_key select_key(const decoded_jwt_t& decoded, const std::string& token_alg,
                       const std::vector<signing_key>& keys) {
  const auto header_kid = string_claim(decoded.get_header_json(), "kid");
  const bool has_kid = header_kid.has_value() && !header_kid->empty();
  const std::string kid = has_kid ? *header_kid : std::string();

  std::vector<const signing_key*> candidates;

  for (const auto& key : keys) {
    if (has_kid && key.kid != kid) {
      continue;
    }

    if (!key_supports_algorithm(key, token_alg)) {
      continue;
    }

    candidates.push_back(&key);
  }

  if (candidates.empty()) {
    if (has_kid) {
      throw unknown_signing_key("no usable signing key for kid \"" + log_value(kid) + "\"");
    }

    throw std::runtime_error("no usable signing key for algorithm " + log_value(token_alg));
  }

  if (candidates.size() > 1) {
    throw std::runtime_error(has_kid ? "ambiguous signing key selection for kid \"" + log_value(kid) + "\""
                                     : "ambiguous signing key selection: the token has no kid and the issuer has "
                                       "multiple usable keys");
  }

  return *candidates.front();
}

void verify_signature(const decoded_jwt_t& decoded, const std::string& token_alg, const std::vector<signing_key>& keys,
                      std::size_t clock_skew_seconds) {
  const signing_key key = select_key(decoded, token_alg, keys);
  const auto verifier = make_verifier(key, token_alg, clock_skew_seconds);

  if (!verifier.has_value()) {
    throw std::runtime_error("JWT signature verification failed");
  }

  try {
    verifier->verify(decoded);
  } catch (const std::exception&) {
    // Signature failures with a known key never trigger a refresh: that would let
    // an attacker turn authentication attempts into JWKS requests.
    throw std::runtime_error("JWT signature verification failed");
  }
}

workload_validation build_identity(const picojson::object& payload, const issuer_config& issuer) {
  const auto subject = string_claim(payload, "sub");

  if (!subject.has_value() || subject->empty() || subject->length() > max_subject_length ||
      !is_printable_ascii(*subject)) {
    throw std::runtime_error("token has no usable subject (sub) claim");
  }

  const auto service_account = parse_service_account_subject(*subject);

  if (issuer.kubernetes && !service_account.has_value()) {
    throw std::runtime_error("token subject is not a Kubernetes ServiceAccount subject");
  }

  validate_kubernetes_claims(payload, service_account, issuer.kubernetes);

  std::string identity_value = *subject;

  // ``["sub"]`` is the documented spelling of the historical subject identity.
  // Keep it on that path: a Kubernetes subject contains ':' and would fail the
  // composed-claim validation, although the subject itself was already checked.
  const bool subject_identity = issuer.identity_claims.size() == 1 && issuer.identity_claims.front() == "sub";

  if (!issuer.identity_claims.empty() && !subject_identity) {
    std::string composed;

    for (const auto& claim : issuer.identity_claims) {
      const auto value = string_claim(payload, claim.c_str());

      if (!value.has_value() || value->empty() || value->length() > max_subject_length ||
          !is_printable_claim_value(*value) || value->find(':') != std::string::npos) {
        throw std::runtime_error("token has no usable \"" + claim + "\" claim");
      }

      if (!composed.empty()) {
        composed += ':';
      }

      composed += *value;
    }

    identity_value = std::move(composed);
  }

  workload_validation result;
  result.issuer_name = issuer.name;
  result.subject = identity_value;
  result.identity = issuer.name + ":" + identity_value;
  result.payload = payload;

  if (result.identity.length() > max_identity_length) {
    throw std::runtime_error("authenticated identity is too long");
  }

  return result;
}

}  // namespace

workload_validation validate_workload_token(const std::vector<const issuer_config*>& trusted_issuers,
                                            const std::string& token, const signing_key_loader& load_keys,
                                            const signing_key_refresher& refresh_keys, long unix_time,
                                            long clock_skew_seconds) {
  if (token.empty()) {
    throw std::runtime_error("bearer token is empty");
  }

  if (token.length() > max_token_length) {
    throw std::runtime_error("bearer token is too large");
  }

  const decoded_jwt_t decoded = decode_or_throw(token);
  const std::string token_alg = algorithm_or_throw(decoded);
  const picojson::object payload = decoded.get_payload_json();

  // Temporal claims are checked before any key lookup. This can only deny access,
  // never grant it, and it keeps expired or not-yet-valid tokens from causing
  // JWKS traffic. Their trustworthiness does not matter for a rejection.
  validate_temporal_claims(payload, static_cast<double>(unix_time), static_cast<double>(clock_skew_seconds));

  const issuer_config* issuer = select_issuer(trusted_issuers, payload);
  const auto skew = static_cast<std::size_t>(clock_skew_seconds);

  try {
    verify_signature(decoded, token_alg, load_keys(*issuer), skew);
  } catch (const unknown_signing_key&) {
    // Signing key rotation: the issuer may have published the key after our last
    // refresh. Refresh at most once, and only when the refresh throttle allows it.
    const auto refreshed_keys = refresh_keys(*issuer);

    if (!refreshed_keys.has_value()) {
      throw;
    }

    verify_signature(decoded, token_alg, *refreshed_keys, skew);
  }

  const auto token_issuer = string_claim(payload, "iss");

  if (!token_issuer.has_value() || issuer->issuer != *token_issuer) {
    throw std::runtime_error("token issuer does not match the configured issuer");
  }

  validate_audience(payload, *issuer);

  return build_identity(payload, *issuer);
}
