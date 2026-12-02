#include "jwks_store.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include "postgres.h"
//
#include "miscadmin.h"
#include "utils/elog.h"
}

#include "http_cache.hpp"
#include "jwk.hpp"
#include "pg_utils.hpp"
#include "url_scheme.hpp"

namespace {

constexpr int poll_interval_microseconds = 25 * 1000;
constexpr int max_refresh_attempts = 5;

enum class wait_result { payload, retry, stop };

struct wait_outcome {
  wait_result result = wait_result::stop;
  std::optional<pg::cached_payload> payload;
};

struct fetch_result {
  std::string body;
  std::int64_t request_started_at;
};
constexpr long max_wait_seconds = 5;
constexpr long microseconds_per_second = long{1000} * 1000;
constexpr long microseconds_per_millisecond = 1000;

picojson::value parse_json_or_throw(const std::string& body, const std::string& what) {
  picojson::value document;
  const std::string parse_error = picojson::parse(document, body);

  if (!parse_error.empty()) {
    throw std::runtime_error(what + " is not valid JSON: " + parse_error);
  }

  return document;
}

std::string extract_jwks_uri(const picojson::value& discovery, const issuer_config& issuer, bool allow_insecure_http) {
  if (!discovery.is<picojson::object>()) {
    throw std::runtime_error("OIDC discovery document for issuer \"" + issuer.name + "\" is not a JSON object");
  }

  const auto& object = discovery.get<picojson::object>();

  // The document must describe the issuer that we asked about.
  const auto issuer_it = object.find("issuer");

  if (issuer_it == object.end() || !issuer_it->second.is<std::string>() ||
      issuer_it->second.get<std::string>() != issuer.issuer) {
    throw std::runtime_error("OIDC discovery document for issuer \"" + issuer.name +
                             "\" does not name the configured issuer");
  }

  const auto it = object.find("jwks_uri");

  if (it == object.end() || !it->second.is<std::string>() || it->second.get<std::string>().empty()) {
    throw std::runtime_error("OIDC discovery document for issuer \"" + issuer.name + "\" has no jwks_uri");
  }

  const auto jwks_uri = it->second.get<std::string>();

  // The discovered URL comes from a remote document, not from the administrator.
  // A local file would let the endpoint choose an arbitrary path on the server.
  switch (classify_url_scheme(jwks_uri)) {
    case url_scheme::https:
      return jwks_uri;
    case url_scheme::http:
      if (allow_insecure_http) {
        return jwks_uri;
      }
      break;
    case url_scheme::file:
    case url_scheme::unsupported:
      break;
  }

  throw std::runtime_error("OIDC discovery document for issuer \"" + issuer.name +
                           "\" points to an unsupported jwks_uri");
}

class store {
 public:
  store(issuer_config issuer, jwks_settings settings)
      : issuer_(std::move(issuer))
      , settings_(std::move(settings))
      , cache_(&pg::http_cache::get_instance())
      , jwks_key_("jwks:" + issuer_.name)
      , discovery_key_("discovery:" + issuer_.name)
      , jwks_slot_("refresh:jwks:" + issuer_.name)
      , discovery_slot_("refresh:discovery:" + issuer_.name) {}

  std::string resolve_jwks_uri() {
    if (!issuer_.jwks_uri.empty()) {
      return issuer_.jwks_uri;
    }

    const std::string url = issuer_info_url(issuer_.issuer);
    const fetch_result fetched = fetch_json_cached(discovery_key_, url, discovery_slot_, "OIDC discovery document");

    try {
      return extract_jwks_uri(parse_json_or_throw(fetched.body, "OIDC discovery document"), issuer_,
                              settings_.http.allow_insecure_http);
    } catch (const std::exception&) {
      cache_->invalidate(discovery_key_, url, fetched.request_started_at);
      throw;
    }
  }

  std::vector<signing_key> load() {
    const std::string uri = resolve_jwks_uri();
    const fetch_result fetched = fetch_json_cached(jwks_key_, uri, jwks_slot_, "JWKS");

    try {
      return parse_signing_keys(parse_json_or_throw(fetched.body, "JWKS document"));
    } catch (const std::exception&) {
      // Do not keep serving a body that cannot be parsed. Invalidate with the
      // original fetch token, not the current time, so a concurrent newer
      // response is not rejected as older.
      cache_->invalidate(jwks_key_, uri, fetched.request_started_at);
      throw;
    }
  }

  std::optional<std::vector<signing_key>> refresh() {
    const std::string uri = resolve_jwks_uri();

    const auto acquired = cache_->try_acquire_refresh_slot(jwks_slot_, settings_.refresh_interval_seconds);

    if (!acquired.has_value()) {
      elog(DEBUG1, "JWKS refresh for issuer \"%s\" is throttled", issuer_.name.c_str());
      return std::nullopt;
    }

    http_client http;
    const std::int64_t started = pg::request_start_micros();
    const http_response response = http.fetch(uri, settings_.http);

    std::vector<signing_key> keys;

    try {
      keys = parse_signing_keys(parse_json_or_throw(response.body, "JWKS document"));
    } catch (const std::exception&) {
      // An invalid response must not leave the previous key set in place: the
      // documented policy is to fail closed until the endpoint is healthy.
      cache_->invalidate(jwks_key_, uri, started);
      throw;
    }

    if (response.cache_forbidden) {
      // The new key set must replace the cached one, and the slot must be free
      // so later connections can fetch it again.
      cache_->invalidate(jwks_key_, uri, started);
      cache_->release_refresh_slot(jwks_slot_, *acquired);
      elog(DEBUG1, "JWKS for issuer \"%s\" must not be cached", issuer_.name.c_str());
    } else if (!cache_->store(jwks_key_, uri, response.body, settings_.cache_ttl_seconds, settings_.max_stale_seconds,
                              started)) {
      elog(DEBUG1, "JWKS for issuer \"%s\" was not cached", issuer_.name.c_str());
    }

    return keys;
  }

 private:
  fetch_result fetch_json_cached(const std::string& key, const std::string& url, const std::string& slot,
                                 const char* what) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(std::min(settings_.http.request_timeout_seconds, max_wait_seconds));

    for (int attempt = 0; attempt < max_refresh_attempts; ++attempt) {
      const auto cached = cache_->lookup(key, url);

      if (cached.has_value() && cached->fresh) {
        elog(DEBUG1, "Using cached %s for issuer \"%s\"", what, issuer_.name.c_str());
        return {.body = cached->payload, .request_started_at = cached->request_started_at};
      }

      const auto acquired = cache_->try_acquire_refresh_slot(slot, settings_.refresh_interval_seconds);

      if (acquired.has_value()) {
        http_client http;
        const std::int64_t started = pg::request_start_micros();

        try {
          const http_response response = http.fetch(url, settings_.http);

          if (response.cache_forbidden) {
            // Do not keep an older document: a removed key or a stale discovery
            // document must not stay usable. Release the slot so waiting
            // backends fetch the document themselves.
            cache_->invalidate(key, url, started);
            cache_->release_refresh_slot(slot, *acquired);
            elog(DEBUG1, "%s for issuer \"%s\" must not be cached", what, issuer_.name.c_str());
          } else if (!cache_->store(key, url, response.body, settings_.cache_ttl_seconds, settings_.max_stale_seconds,
                                    started)) {
            elog(DEBUG1, "%s for issuer \"%s\" was not cached", what, issuer_.name.c_str());
          }

          return {.body = response.body, .request_started_at = started};
        } catch (const std::exception& ex) {
          // The request can take up to http_timeout seconds. Read the cache again:
          // the previously examined copy may be past usable_until by now.
          const auto fallback = reuse_usable_cache(key, url, what);

          if (fallback.has_value()) {
            elog(COMMERROR, "Failed to refresh %s for issuer \"%s\", using cached copy: %s", what, issuer_.name.c_str(),
                 ex.what());
            return {.body = fallback->payload, .request_started_at = fallback->request_started_at};
          }

          throw std::runtime_error(std::string("failed to fetch ") + what + " for issuer \"" + issuer_.name +
                                   "\" from \"" + url + "\": " + ex.what());
        }
      }

      const auto stale = reuse_usable_cache(key, url, what);

      if (stale.has_value()) {
        return {.body = stale->payload, .request_started_at = stale->request_started_at};
      }

      // Another backend is fetching. Wait for it to publish, and retry when it
      // releases the slot after a non-cacheable response instead of failing.
      // All attempts share one deadline, so a provider outage cannot multiply
      // the wait.
      const auto outcome = wait_for_payload(key, url, slot, what, deadline);

      if (outcome.result == wait_result::payload) {
        return {.body = outcome.payload->payload, .request_started_at = outcome.payload->request_started_at};
      }

      if (outcome.result != wait_result::retry) {
        break;
      }
    }

    throw std::runtime_error(std::string("no cached ") + what + " for issuer \"" + issuer_.name +
                             "\" and a concurrent refresh did not complete in time");
  }

  [[nodiscard]] std::optional<pg::cached_payload> reuse_usable_cache(const std::string& key, const std::string& url,
                                                                     const char* what) const {
    const auto entry = cache_->lookup(key, url);

    if (!entry.has_value()) {
      return std::nullopt;
    }

    elog(DEBUG1, "Using stale cached %s for issuer \"%s\"", what, issuer_.name.c_str());
    return entry;
  }

  [[nodiscard]] wait_outcome wait_for_payload(const std::string& key, const std::string& url, const std::string& slot,
                                              const char* what, std::chrono::steady_clock::time_point deadline) const {
    long waited_microseconds = 0;

    while (std::chrono::steady_clock::now() < deadline) {
      if (InterruptPending != 0) {
        return {};
      }

      pg_usleep(poll_interval_microseconds);
      waited_microseconds += poll_interval_microseconds;

      const auto cached = cache_->lookup(key, url);

      if (cached.has_value()) {
        elog(DEBUG1, "Picked up %s for issuer \"%s\" after waiting %ld ms", what, issuer_.name.c_str(),
             waited_microseconds / microseconds_per_millisecond);
        return {.result = wait_result::payload, .payload = cached};
      }

      if (!cache_->refresh_slot_held(slot)) {
        elog(DEBUG1, "Refresh slot for issuer \"%s\" was released; retrying", issuer_.name.c_str());
        return {.result = wait_result::retry, .payload = std::nullopt};
      }
    }

    return {};
  }

  issuer_config issuer_;
  jwks_settings settings_;
  pg::http_cache* cache_;
  std::string jwks_key_;
  std::string discovery_key_;
  std::string jwks_slot_;
  std::string discovery_slot_;
};

}  // namespace

namespace jwks_store {

std::vector<signing_key> load(const issuer_config& issuer, const jwks_settings& settings) {
  return store(issuer, settings).load();
}

std::optional<std::vector<signing_key>> refresh(const issuer_config& issuer, const jwks_settings& settings) {
  return store(issuer, settings).refresh();
}

}  // namespace jwks_store
