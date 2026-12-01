#include "workload_auth.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr size_t max_token_length = 16 * 1024;
constexpr size_t max_identity_length = 1024;
constexpr size_t max_subject_length = 512;

struct service_account_subject {
  std::string ns;
  std::string name;
};

// Token-controlled strings end up in server log lines; strip anything that could
// forge a log record and cap the length.
std::string log_value(std::string_view value, size_t max_length = 128) {
  std::string result;
  result.reserve(std::min(value.length(), max_length));

  for (const char c : value) {
    if (result.size() >= max_length) {
      result += "...";
      break;
    }

    result += (c > 0x20 && c < 0x7f) ? c : '?';
  }

  return result;
}

bool is_printable_ascii(std::string_view value) {
  return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c > 0x20 && c < 0x7f; });
}

bool is_identifier_char(unsigned char c) {
  return std::isalnum(c) != 0 || c == '.' || c == '_' || c == '-';
}

// Parses "system:serviceaccount:<namespace>:<name>" strictly. Anything else is
// not a Kubernetes ServiceAccount subject.
std::optional<service_account_subject> parse_service_account_subject(std::string_view subject) {
  static constexpr std::string_view prefix = "system:serviceaccount:";

  if (!subject.starts_with(prefix)) {
    return std::nullopt;
  }

  const std::string_view rest = subject.substr(prefix.length());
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
    if (part->length() > 253 || !std::all_of(part->begin(), part->end(), is_identifier_char)) {
      return std::nullopt;
    }
  }

  return service_account_subject{std::string(ns), std::string(name)};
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

  for (const auto& audience : token_audiences) {
    if (std::find(issuer.audiences.begin(), issuer.audiences.end(), audience) != issuer.audiences.end()) {
      return;
    }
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
      throw std::runtime_error("token has no kubernetes.io claim but the issuer requires a Kubernetes workload "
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

decoded_jwt_t decode_or_throw(const std::string& token) {
  try {
    return jwt::decode(token);
  } catch (const std::exception&) {
    throw std::runtime_error("bearer token is not a well-formed JWT");
  }
}

signing_key select_key(const decoded_jwt_t& decoded, const std::string& token_alg, const std::vector<signing_key>& keys,
                       std::string& kid) {
  const auto header_kid = string_claim(decoded.get_header_json(), "kid");
  const bool has_kid = header_kid.has_value() && !header_kid->empty();

  if (has_kid) {
    kid = *header_kid;
  }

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

  std::string token_alg;

  try {
    token_alg = decoded.get_header_claim("alg").as_string();
  } catch (const std::exception&) {
    throw std::runtime_error("bearer token has no algorithm (alg) header");
  }

  if (!is_supported_algorithm(token_alg)) {
    throw std::runtime_error("unsupported JWT algorithm \"" + log_value(token_alg) + "\"");
  }

  const picojson::object payload = decoded.get_payload_json();

  // Temporal claims are checked before any key lookup. This can only deny access,
  // never grant it, and it keeps expired or not-yet-valid tokens from causing
  // JWKS traffic. Their trustworthiness does not matter for a rejection.
  validate_temporal_claims(payload, static_cast<double>(unix_time), static_cast<double>(clock_skew_seconds));

  const auto issuer_name = string_claim(payload, "iss");

  if (!issuer_name.has_value() || issuer_name->empty()) {
    throw std::runtime_error("token has no issuer (iss) claim");
  }

  const issuer_config* issuer = nullptr;

  for (const auto* candidate : trusted_issuers) {
    if (candidate->issuer == *issuer_name) {
      issuer = candidate;
      break;
    }
  }

  if (issuer == nullptr) {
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

  const auto verify_with = [&](const std::vector<signing_key>& keys) {
    std::string kid;
    const signing_key key = select_key(decoded, token_alg, keys, kid);
    const auto verifier = make_verifier(key, token_alg, clock_skew_seconds);

    if (!verifier.has_value()) {
      throw std::runtime_error("JWT signature verification failed");
    }

    try {
      verifier->verify(decoded);
    } catch (const std::exception&) {
      // Signature failures with a known key never trigger a refresh: that would
      // let an attacker turn auth attempts into JWKS requests.
      throw std::runtime_error("JWT signature verification failed");
    }
  };

  try {
    verify_with(load_keys(*issuer));
  } catch (const unknown_signing_key&) {
    // Signing key rotation: the issuer may have published the key after our last
    // refresh. Refresh at most once, and only when the refresh throttle allows it.
    if (!refresh_keys(*issuer)) {
      throw;
    }

    verify_with(load_keys(*issuer));
  }

  if (issuer->issuer != *issuer_name) {
    throw std::runtime_error("token issuer does not match the configured issuer");
  }

  validate_audience(payload, *issuer);

  const auto subject = string_claim(payload, "sub");

  if (!subject.has_value() || subject->empty() || subject->length() > max_subject_length ||
      !is_printable_ascii(*subject)) {
    throw std::runtime_error("token has no usable subject (sub) claim");
  }

  const auto service_account = parse_service_account_subject(*subject);

  if (issuer->kubernetes && !service_account.has_value()) {
    throw std::runtime_error("token subject is not a Kubernetes ServiceAccount subject");
  }

  validate_kubernetes_claims(payload, service_account, issuer->kubernetes);

  workload_validation result;
  result.issuer_name = issuer->name;
  result.subject = *subject;
  result.identity = issuer->name + ":" + *subject;
  result.payload = payload;

  if (result.identity.length() > max_identity_length) {
    throw std::runtime_error("authenticated identity is too long");
  }

  return result;
}
