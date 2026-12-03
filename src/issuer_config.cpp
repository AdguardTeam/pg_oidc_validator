#include "issuer_config.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "picojson_include.hpp"
#include "url_scheme.hpp"

namespace {

constexpr size_t max_name_length = 64;
constexpr size_t max_issuer_length = 1024;
constexpr size_t max_audience_length = 256;
constexpr size_t max_audiences = 16;
constexpr unsigned char first_printable_ascii = 0x20;
constexpr unsigned char last_printable_ascii = 0x7e;
constexpr std::string_view name_separators = "._-";

bool is_printable_ascii(std::string_view value) {
  return std::ranges::all_of(value,
                             [](unsigned char c) { return c > first_printable_ascii && c <= last_printable_ascii; });
}

bool is_valid_name(std::string_view name) {
  if (name.empty() || name.length() > max_name_length) {
    return false;
  }

  const auto is_alnum = [](unsigned char c) { return std::isalnum(c) != 0; };

  if (!is_alnum(static_cast<unsigned char>(name.front()))) {
    return false;
  }

  return std::ranges::all_of(name, [&](unsigned char c) {
    return is_alnum(c) || name_separators.find(static_cast<char>(c)) != std::string_view::npos;
  });
}

std::string require_string(const picojson::object& object, const char* field, const std::string& where) {
  const auto it = object.find(field);

  if (it == object.end()) {
    throw std::runtime_error(where + ": required field \"" + field + "\" is missing");
  }

  if (!it->second.is<std::string>()) {
    throw std::runtime_error(where + ": field \"" + field + "\" must be a string");
  }

  return it->second.get<std::string>();
}

void reject_unknown_fields(const picojson::object& object, const std::string& where) {
  static const std::vector<std::string> allowed = {"name",       "issuer",  "jwks_uri",       "audiences",
                                                   "kubernetes", "profile", "identity_claims"};

  for (const auto& [key, _] : object) {
    if (std::ranges::find(allowed, key) == allowed.end()) {
      std::string message = where;
      message += ": unknown field \"";
      message += key;
      message += "\"";
      throw std::runtime_error(message);
    }
  }
}

void validate_jwks_uri(const std::string& uri, bool allow_insecure_http, const std::string& where) {
  switch (classify_url_scheme(uri)) {
    case url_scheme::https:
    case url_scheme::file:
      return;
    case url_scheme::http:
      if (allow_insecure_http) {
        return;
      }
      throw std::runtime_error(where +
                               ": jwks_uri uses plain HTTP; set pg_oidc_validator.allow_insecure_http to permit it");
    case url_scheme::unsupported:
      throw std::runtime_error(where + ": jwks_uri must be an https://, file:// or absolute path URL, got \"" +
                               url_scheme_name(uri) + "\"");
  }
}

void validate_name(const picojson::object& object, const std::string& where, issuer_config& out) {
  out.name = require_string(object, "name", where);

  if (!is_valid_name(out.name)) {
    throw std::runtime_error(where + ": name must be 1-" + std::to_string(max_name_length) +
                             " characters of [A-Za-z0-9._-] and must start with a letter or digit");
  }
}

void validate_profile(const picojson::object& object, const std::string& where, issuer_config& out) {
  const auto profile_it = object.find("profile");

  if (profile_it == object.end()) {
    out.profile = out.name;
    return;
  }

  if (!profile_it->second.is<std::string>()) {
    throw std::runtime_error(where + ": field \"profile\" must be a string");
  }

  out.profile = profile_it->second.get<std::string>();

  if (!is_valid_name(out.profile)) {
    throw std::runtime_error(where + ": profile must be 1-" + std::to_string(max_name_length) +
                             " characters of [A-Za-z0-9._-] and must start with a letter or digit");
  }
}

void validate_issuer_and_jwks(const picojson::object& object, const std::string& where, bool allow_insecure_http,
                              issuer_config& out) {
  out.issuer = require_string(object, "issuer", where);

  if (out.issuer.empty() || out.issuer.length() > max_issuer_length || !is_printable_ascii(out.issuer)) {
    throw std::runtime_error(where + ": issuer must be a non-empty printable string without spaces");
  }

  const auto jwks_it = object.find("jwks_uri");

  if (jwks_it != object.end()) {
    if (!jwks_it->second.is<std::string>()) {
      throw std::runtime_error(where + ": field \"jwks_uri\" must be a string");
    }

    out.jwks_uri = jwks_it->second.get<std::string>();
  }

  if (out.jwks_uri.empty()) {
    const auto scheme = classify_url_scheme(out.issuer);

    if (scheme != url_scheme::https && scheme != url_scheme::http) {
      throw std::runtime_error(where + ": jwks_uri is required when issuer is not an http(s) URL");
    }

    if (scheme == url_scheme::http && !allow_insecure_http) {
      throw std::runtime_error(where +
                               ": issuer uses plain HTTP and no jwks_uri is set; set "
                               "pg_oidc_validator.allow_insecure_http to permit discovery over HTTP");
    }

    return;
  }

  if (out.jwks_uri.length() > max_issuer_length || !is_printable_ascii(out.jwks_uri)) {
    throw std::runtime_error(where + ": jwks_uri must be a printable string without spaces");
  }

  validate_jwks_uri(out.jwks_uri, allow_insecure_http, where);
}

void validate_audiences(const picojson::object& object, const std::string& where, issuer_config& out) {
  const auto audiences_it = object.find("audiences");

  if (audiences_it == object.end()) {
    throw std::runtime_error(where + ": required field \"audiences\" is missing");
  }

  if (!audiences_it->second.is<picojson::array>()) {
    throw std::runtime_error(where + ": field \"audiences\" must be an array of strings");
  }

  const auto& audiences = audiences_it->second.get<picojson::array>();

  if (audiences.empty() || audiences.size() > max_audiences) {
    throw std::runtime_error(where + ": audiences must contain 1-" + std::to_string(max_audiences) + " entries");
  }

  for (const auto& audience : audiences) {
    if (!audience.is<std::string>()) {
      throw std::runtime_error(where + ": field \"audiences\" must be an array of strings");
    }

    const auto& audience_string = audience.get<std::string>();

    if (audience_string.empty() || audience_string.length() > max_audience_length ||
        !is_printable_ascii(audience_string)) {
      throw std::runtime_error(where + ": audience must be a non-empty printable string without spaces");
    }

    out.audiences.push_back(audience_string);
  }
}

void validate_identity_claims(const picojson::object& object, const std::string& where, issuer_config& out) {
  const auto claims_it = object.find("identity_claims");

  if (claims_it == object.end()) {
    return;
  }

  if (!claims_it->second.is<picojson::array>()) {
    throw std::runtime_error(where + ": field \"identity_claims\" must be an array of strings");
  }

  const auto& claims = claims_it->second.get<picojson::array>();

  if (claims.empty()) {
    throw std::runtime_error(where + ": field \"identity_claims\" must not be empty");
  }

  if (claims.size() > 4) {
    throw std::runtime_error(where + ": field \"identity_claims\" has more than 4 entries");
  }

  for (const auto& claim : claims) {
    if (!claim.is<std::string>()) {
      throw std::runtime_error(where + ": field \"identity_claims\" must be an array of strings");
    }

    const auto name = claim.get<std::string>();

    if (!is_valid_name(name)) {
      throw std::runtime_error(where + ": identity claim must be 1-" + std::to_string(max_name_length) +
                               " characters of [A-Za-z0-9._-] and must start with a letter or digit");
    }

    if (std::ranges::find(out.identity_claims, name) != out.identity_claims.end()) {
      throw std::runtime_error(where + ": identity claim \"" + name + "\" is listed more than once");
    }

    out.identity_claims.push_back(name);
  }
}

void validate_kubernetes_flag(const picojson::object& object, const std::string& where, issuer_config& out) {
  const auto kubernetes_it = object.find("kubernetes");

  if (kubernetes_it == object.end()) {
    return;
  }

  if (!kubernetes_it->second.is<bool>()) {
    throw std::runtime_error(where + ": field \"kubernetes\" must be a boolean");
  }

  out.kubernetes = kubernetes_it->second.get<bool>();
}

void validate(const picojson::value& value, size_t index, bool allow_insecure_http, issuer_config& out) {
  const std::string where = "issuer entry #" + std::to_string(index + 1);

  if (!value.is<picojson::object>()) {
    throw std::runtime_error(where + ": entry must be a JSON object");
  }

  const auto& object = value.get<picojson::object>();
  reject_unknown_fields(object, where);

  validate_name(object, where, out);
  validate_profile(object, where, out);
  validate_issuer_and_jwks(object, where, allow_insecure_http, out);
  validate_audiences(object, where, out);
  validate_kubernetes_flag(object, where, out);
  validate_identity_claims(object, where, out);

  if (out.kubernetes && !out.identity_claims.empty() &&
      (out.identity_claims.size() != 1 || out.identity_claims.front() != "sub")) {
    throw std::runtime_error(where + ": a Kubernetes issuer must use the \"sub\" identity claim");
  }
}

}  // namespace

issuer_registry issuer_registry::parse(std::string_view json, bool allow_insecure_http) {
  const std::string document_text(json);
  picojson::value document;
  const std::string parse_error = picojson::parse(document, document_text);

  if (!parse_error.empty()) {
    throw std::runtime_error("pg_oidc_validator.issuers is not valid JSON: " + parse_error);
  }

  if (!document.is<picojson::array>()) {
    throw std::runtime_error("pg_oidc_validator.issuers must be a JSON array");
  }

  const auto& entries = document.get<picojson::array>();

  if (entries.empty()) {
    throw std::runtime_error("pg_oidc_validator.issuers must contain at least one issuer");
  }

  issuer_registry registry;
  registry.issuers_.reserve(entries.size());

  for (size_t i = 0; i < entries.size(); ++i) {
    issuer_config entry;
    validate(entries[i], i, allow_insecure_http, entry);

    const bool duplicate_name = std::ranges::any_of(
        registry.issuers_, [&](const issuer_config& existing) { return existing.name == entry.name; });

    if (duplicate_name) {
      throw std::runtime_error("issuer entry #" + std::to_string(i + 1) + ": duplicate name \"" + entry.name + "\"");
    }

    const bool duplicate_issuer = std::ranges::any_of(
        registry.issuers_, [&](const issuer_config& existing) { return existing.issuer == entry.issuer; });

    if (duplicate_issuer) {
      throw std::runtime_error("issuer entry #" + std::to_string(i + 1) + ": duplicate issuer \"" + entry.issuer +
                               "\"");
    }

    registry.by_issuer_.emplace(entry.issuer, registry.issuers_.size());
    registry.issuers_.push_back(std::move(entry));
  }

  return registry;
}

const issuer_config* issuer_registry::find_by_issuer(std::string_view issuer) const {
  const auto it = by_issuer_.find(std::string(issuer));

  if (it == by_issuer_.end()) {
    return nullptr;
  }

  return &issuers_[it->second];
}

std::vector<const issuer_config*> issuer_registry::select_for_rule(std::string_view hba_issuer) const {
  const issuer_config* anchor = find_by_issuer(hba_issuer);

  if (anchor == nullptr) {
    throw std::runtime_error("pg_hba.conf oauth issuer \"" + std::string(hba_issuer) +
                             "\" is not configured in pg_oidc_validator.issuers");
  }

  std::vector<const issuer_config*> selected;

  for (const auto& entry : issuers_) {
    if (entry.profile == anchor->profile) {
      selected.push_back(&entry);
    }
  }

  return selected;
}
