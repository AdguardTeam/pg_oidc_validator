#include <jwt-cpp/jwt.h>

#include <iterator>
#include <ranges>
#include <sstream>
#include <string>

#include "http_cache.hpp"
#include "http_client.hpp"
#include "issuer_config.hpp"
#include "jwk.hpp"
#include "jwks_store.hpp"
#include "log_utils.hpp"
#include "pg_utils.hpp"
#include "picojson_include.hpp"
#include "workload_auth.hpp"

constexpr const char* module_name = "pg_oidc_validator";
#ifndef PG_OIDC_VALIDATOR_VERSION
#define PG_OIDC_VALIDATOR_VERSION "1.1.0-adg.3"
#endif

constexpr const char* module_version = PG_OIDC_VALIDATOR_VERSION;

namespace defaults {

constexpr int jwks_cache_ttl_seconds = 600;
constexpr int jwks_cache_ttl_max_seconds = 86400;
constexpr int jwks_max_stale_seconds = 3600;
constexpr int jwks_max_stale_max_seconds = 86400;
constexpr int jwks_refresh_interval_seconds = 30;
constexpr int jwks_refresh_interval_max_seconds = 3600;
constexpr int http_timeout_seconds = 10;
constexpr int http_timeout_max_seconds = 60;
constexpr int clock_skew_seconds = 30;
constexpr int clock_skew_max_seconds = 300;
constexpr long max_connect_timeout_seconds = 5;

}  // namespace defaults

extern "C" {
#include "postgres.h"
//
#include "fmgr.h"
#include "libpq/libpq-be.h"
#include "libpq/oauth.h"
#include "miscadmin.h"
#include "utils/guc.h"

PG_MODULE_MAGIC_EXT(.name = module_name, .version = module_version);
}

void validator_shutdown(ValidatorModuleState* state);
bool validate_token(const ValidatorModuleState* state, const char* token, const char* role,
                    ValidatorModuleResult* result);

static const OAuthValidatorCallbacks validator_callbacks = {PG_OAUTH_VALIDATOR_MAGIC, nullptr, validator_shutdown,
                                                            validate_token};

extern "C" {
const OAuthValidatorCallbacks* _PG_oauth_validator_module_init(void) { return &validator_callbacks; }
}

static char* authn_field = nullptr;

// When non-empty, the validator uses this URL (instead of pg_hba's `issuer=`)
static char* discovery_url_override = nullptr;

// Multi-issuer trust configuration. When set, the pg_hba `issuer` option selects
// one or more entries from this list instead of naming a single OIDC issuer.
static char* issuers_json = nullptr;

static int jwks_cache_ttl_seconds = defaults::jwks_cache_ttl_seconds;
static int jwks_max_stale_seconds = defaults::jwks_max_stale_seconds;
static int jwks_refresh_interval_seconds = defaults::jwks_refresh_interval_seconds;
static int http_timeout_seconds = defaults::http_timeout_seconds;
static int clock_skew_seconds = defaults::clock_skew_seconds;
static bool allow_insecure_http = false;
static char* ca_bundle = nullptr;

extern "C" void _PG_init() {
  DefineCustomStringVariable("pg_oidc_validator.authn_field",
                             gettext_noop("OAuth field used for matching PostgreSQL users"), nullptr, &authn_field,
                             "sub", PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomStringVariable(
      "pg_oidc_validator.discovery_url_override",
      gettext_noop("If set, fetch OIDC discovery and JWKS from this URL instead of the pg_hba issuer."),
      gettext_noop("The JWT `iss` claim is still validated against the pg_hba issuer."), &discovery_url_override, "",
      PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomStringVariable(
      "pg_oidc_validator.issuers", gettext_noop("JSON array of explicitly trusted OIDC issuers."),
      gettext_noop("When set, the pg_hba `issuer` option must be the issuer URL of one entry, and the rule trusts "
                   "every entry that shares its profile."),
      &issuers_json, "", PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomIntVariable("pg_oidc_validator.jwks_cache_ttl",
                          gettext_noop("Seconds a JWKS may be used without a refresh."), nullptr,
                          &jwks_cache_ttl_seconds, defaults::jwks_cache_ttl_seconds, 0,
                          defaults::jwks_cache_ttl_max_seconds, PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomIntVariable("pg_oidc_validator.jwks_max_stale",
                          gettext_noop("Seconds a cached JWKS stays usable while its endpoint is unavailable."),
                          nullptr, &jwks_max_stale_seconds, defaults::jwks_max_stale_seconds, 0,
                          defaults::jwks_max_stale_max_seconds, PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomIntVariable("pg_oidc_validator.jwks_refresh_interval",
                          gettext_noop("Minimum seconds between JWKS refresh attempts for one issuer."), nullptr,
                          &jwks_refresh_interval_seconds, defaults::jwks_refresh_interval_seconds, 1,
                          defaults::jwks_refresh_interval_max_seconds, PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomIntVariable("pg_oidc_validator.http_timeout", gettext_noop("Timeout in seconds for OIDC HTTP requests."),
                          nullptr, &http_timeout_seconds, defaults::http_timeout_seconds, 1,
                          defaults::http_timeout_max_seconds, PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomIntVariable("pg_oidc_validator.clock_skew",
                          gettext_noop("Allowed clock skew in seconds when validating token times."), nullptr,
                          &clock_skew_seconds, defaults::clock_skew_seconds, 0, defaults::clock_skew_max_seconds,
                          PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomStringVariable(
      "pg_oidc_validator.ca_bundle", gettext_noop("PEM bundle used as the trusted CA for OIDC HTTPS requests."),
      gettext_noop("When empty, the libcurl/OpenSSL default trust store is used. Set this for a private CA."),
      &ca_bundle, "", PGC_SIGHUP, 0, nullptr, nullptr, nullptr);
  DefineCustomBoolVariable(
      "pg_oidc_validator.allow_insecure_http", gettext_noop("Allow plain HTTP for OIDC discovery and JWKS retrieval."),
      gettext_noop("HTTPS certificate verification stays enabled. Enable only when a trusted internal endpoint "
                   "cannot serve HTTPS."),
      &allow_insecure_http, false, PGC_SIGHUP, 0, nullptr, nullptr, nullptr);

  // Reject misspelled pg_oidc_validator.* settings instead of silently keeping
  // them as unused placeholders.
  MarkGUCPrefixReserved("pg_oidc_validator");
}

namespace {

scopes_t parse_scope_option(const char* scope) {
  std::istringstream required_iss(std::string(scope == nullptr ? "" : scope));

  return {std::istream_iterator<std::string>(required_iss), std::istream_iterator<std::string>{}};
}

std::string join_scopes(const scopes_t& scopes) {
  std::string result;

  for (const auto& scope : scopes) {
    if (!result.empty()) {
      result += ", ";
    }

    result += log_utils::sanitize(scope);
  }

  return result;
}

scopes_t scopes_from_claim(const picojson::object& payload, const char* name) {
  const auto it = payload.find(name);

  if (it == payload.end()) {
    return {};
  }

  return parse_jwt_scopes(it->second);
}

bool check_scopes(const scopes_t& required_scopes, const scopes_t& received_scopes) {
  if (required_scopes.empty()) {
    // An explicitly empty scope opts out of scope validation.
    elog(DEBUG1, "Configured scope is empty; skipping scope validation");
    return true;
  }

  if (std::ranges::includes(received_scopes, required_scopes)) {
    return true;
  }

  elog(COMMERROR, "OAuth authorization failed because of scope mismatch. Required scopes: %s. Received scopes: %s",
       join_scopes(required_scopes).c_str(), join_scopes(received_scopes).c_str());
  return false;
}

bool assign_authn_id(ValidatorModuleResult* res, const std::string& identity) {
  try {
    res->authn_id = pg::pg_try([&]() { return pstrdup(identity.c_str()); });
  } catch (const pg::postgres_exception& ex) {
    elog(COMMERROR, "OAuth validation failed: could not allocate identity: %s",
         log_utils::sanitize_message(ex.what(), 512).c_str());
    return false;
  }

  return true;
}

bool validate_legacy_token(const char* token, ValidatorModuleResult* res) {
  set_trusted_ca_bundle(ca_bundle == nullptr ? "" : ca_bundle);

  const scopes_t required_scopes = parse_scope_option(MyProcPort->hba->oauth_scope);
  const std::string issuer = MyProcPort->hba->oauth_issuer;
  const std::string discovery_url =
      (discovery_url_override != nullptr && *discovery_url_override != '\0') ? discovery_url_override : issuer;

  http_client http;
  const auto issuer_info = http.get_json(issuer_info_url(discovery_url));

  if (!issuer_info.is<picojson::object>()) {
    elog(COMMERROR, "OpenID configuration from issuer is not a JSON object");
    return false;
  }

  const auto& issuer_object = issuer_info.get<picojson::object>();

  if (!issuer_object.contains("jwks_uri")) {
    elog(COMMERROR, "jwks_uri not present in issuer info. Is this an OIDC provider?");
    return false;
  }

  const auto jwks_uri = issuer_object.at("jwks_uri").to_str();

  if (jwks_uri.empty()) {
    elog(COMMERROR, "Could not parse JWKS URI from issuer configuration");
    return false;
  }

  const auto jwks_info = http.get_json(jwks_uri);
  const auto decoded_token = jwt::decode(token);
  const std::string jwt_kid = decoded_token.get_header_claim("kid").as_string();
  const auto verifier = configure_verifier_with_jwks(issuer, jwks_info, jwt_kid);
  verifier.verify(decoded_token);
  auto received_scopes = parse_jwt_scopes(decoded_token.get_payload_json()["scp"]);
  const auto json_scope = parse_jwt_scopes(decoded_token.get_payload_json()["scope"]);
  received_scopes.insert(json_scope.begin(), json_scope.end());

  if (!required_scopes.empty() && received_scopes.empty()) {
    elog(COMMERROR, "Access token contains no scopes");
  }

  const auto payload = decoded_token.get_payload_json();

  if (!payload.contains(authn_field)) {
    std::string claims_str;
    for (const auto& kv : payload) {
      if (!claims_str.empty()) {
        claims_str += ", ";
      }
      claims_str += kv.first;
    }
    elog(COMMERROR, "OAuth failed: claim '%s' (authn_field) is missing. Available claims: %s", authn_field,
         claims_str.c_str());
    return false;
  }

  if (!assign_authn_id(res, payload.at(authn_field).to_str())) {
    return false;
  }

  if (required_scopes.empty()) {
    res->authorized = true;
  } else if (issuer_is_azure(issuer)) {
    if (strcmp(authn_field, "sub") == 0) {
      elog(WARNING,
           "sub field is not guaranteed to be unique with Entra ID, consider using a different field for user "
           "matching.");
    }
    // Azure is broken: it expects us to provide full tenant-id
    // qualified scopes for the request, but then it returns the simple name
    // in the JWT instead. This requires a custom matching code.
    res->authorized = azure_scopes_match(required_scopes, received_scopes);
  } else {
    res->authorized = std::ranges::includes(received_scopes, required_scopes);
  }

  if (!res->authorized) {
    elog(COMMERROR, "OAuth authorization failed because of scope mismatch. Required scopes: %s. Received scopes: %s",
         join_scopes(required_scopes).c_str(), join_scopes(received_scopes).c_str());
  } else {
    elog(DEBUG1, "OIDC validator authorizing user as '%s'", res->authn_id);
  }

  return true;
}

bool validate_workload_token_request(const char* token, ValidatorModuleResult* res) {
  set_trusted_ca_bundle(ca_bundle == nullptr ? "" : ca_bundle);

  const issuer_registry registry = issuer_registry::parse(issuers_json, allow_insecure_http);
  const std::vector<const issuer_config*> trusted = registry.select_for_rule(MyProcPort->hba->oauth_issuer);

  jwks_settings settings;
  settings.cache_ttl_seconds = jwks_cache_ttl_seconds;
  settings.max_stale_seconds = jwks_max_stale_seconds;
  settings.refresh_interval_seconds = jwks_refresh_interval_seconds;
  settings.http.request_timeout_seconds = http_timeout_seconds;
  settings.http.connect_timeout_seconds = std::min<long>(http_timeout_seconds, defaults::max_connect_timeout_seconds);
  settings.http.allow_insecure_http = allow_insecure_http;
  settings.http.ca_bundle = ca_bundle == nullptr ? "" : ca_bundle;

  const workload_validation validation = validate_workload_token(
      trusted, token, [&](const issuer_config& issuer) { return jwks_store::load(issuer, settings); },
      [&](const issuer_config& issuer) { return jwks_store::refresh(issuer, settings); },
      static_cast<long>(time(nullptr)), clock_skew_seconds);

  if (!assign_authn_id(res, validation.identity)) {
    return false;
  }

  scopes_t received_scopes = scopes_from_claim(validation.payload, "scp");
  const scopes_t scope_claim = scopes_from_claim(validation.payload, "scope");
  received_scopes.insert(scope_claim.begin(), scope_claim.end());

  res->authorized = check_scopes(parse_scope_option(MyProcPort->hba->oauth_scope), received_scopes);

  if (res->authorized) {
    elog(DEBUG1, "OIDC validator authorizing user as '%s' (issuer '%s')", res->authn_id,
         validation.issuer_name.c_str());
  }

  return true;
}

}  // namespace

bool validate_token(const ValidatorModuleState* state, const char* token, const char* role,
                    ValidatorModuleResult* res) try {
  // initialize return values to deny
  res->authn_id = nullptr;
  res->authorized = false;

  try {
    pg::pg_try([&]() { pg::http_cache::get_instance().attach(); });
  } catch (const pg::postgres_exception& ex) {
    elog(COMMERROR, "Failed to attach to HTTP cache: %s", log_utils::sanitize_message(ex.what(), 512).c_str());
  }

  // Validator delegation would let a valid token assume any role, because this
  // module never authorizes a requested role itself.
  if (MyProcPort->hba->oauth_skip_usermap) {
    elog(COMMERROR, "OAuth authentication failed: delegate_ident_mapping is not supported by %s", module_name);
    return false;
  }

  if (issuers_json != nullptr && *issuers_json != '\0') {
    return validate_workload_token_request(token, res);
  }

  return validate_legacy_token(token, res);
} catch (const std::exception& ex) {
  const std::string message = log_utils::sanitize_message(ex.what(), 512);
  elog(COMMERROR, "OAuth validation failed: %s", message.c_str());
  return false;
} catch (...) {
  elog(COMMERROR, "OAuth validation failed with unknown internal error");
  return false;
}

void validator_shutdown(ValidatorModuleState* /*state*/) {
  // Detach cache manually, otherwise the destructor will try to do it after shmem_exit already completed
  pg::http_cache::get_instance().detach();
}
