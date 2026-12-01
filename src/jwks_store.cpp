#include "jwks_store.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>

extern "C" {
#include "postgres.h"
//
#include "miscadmin.h"
#include "utils/elog.h"
}

#include "http_cache.hpp"
#include "jwk.hpp"
#include "pg_utils.hpp"

namespace {

picojson::value parse_json_or_throw(const std::string& body, const std::string& what) {
  picojson::value document;
  const std::string parse_error = picojson::parse(document, body);

  if (!parse_error.empty()) {
    throw std::runtime_error(what + " is not valid JSON: " + parse_error);
  }

  return document;
}

std::string extract_jwks_uri(const picojson::value& discovery, const std::string& issuer_name) {
  if (!discovery.is<picojson::object>()) {
    throw std::runtime_error("OIDC discovery document for issuer \"" + issuer_name + "\" is not a JSON object");
  }

  const auto& object = discovery.get<picojson::object>();
  const auto it = object.find("jwks_uri");

  if (it == object.end() || !it->second.is<std::string>() || it->second.get<std::string>().empty()) {
    throw std::runtime_error("OIDC discovery document for issuer \"" + issuer_name + "\" has no jwks_uri");
  }

  return it->second.get<std::string>();
}

class store {
 public:
  store(const issuer_config& issuer, const jwks_settings& settings)
      : issuer_(issuer),
        settings_(settings),
        cache_(pg::http_cache::get_instance()),
        jwks_key_("jwks:" + issuer.name),
        discovery_key_("discovery:" + issuer.name),
        jwks_slot_("refresh:jwks:" + issuer.name),
        discovery_slot_("refresh:discovery:" + issuer.name) {}

  std::string resolve_jwks_uri() {
    if (!issuer_.jwks_uri.empty()) {
      return issuer_.jwks_uri;
    }

    const std::string url = issuer_info_url(issuer_.issuer);
    const std::string body = fetch_json_cached(discovery_key_, url, discovery_slot_, "OIDC discovery document");

    try {
      return extract_jwks_uri(parse_json_or_throw(body, "OIDC discovery document"), issuer_.name);
    } catch (const std::exception&) {
      cache_.invalidate(discovery_key_);
      throw;
    }
  }

  std::vector<signing_key> load() {
    const std::string uri = resolve_jwks_uri();
    const std::string body = fetch_json_cached(jwks_key_, uri, jwks_slot_, "JWKS");

    try {
      return parse_signing_keys(parse_json_or_throw(body, "JWKS document"));
    } catch (const std::exception&) {
      // Do not keep serving a body that cannot be parsed.
      cache_.invalidate(jwks_key_);
      throw;
    }
  }

  bool refresh() {
    const std::string uri = resolve_jwks_uri();

    if (!cache_.try_acquire_refresh_slot(jwks_slot_, settings_.refresh_interval_seconds)) {
      elog(DEBUG1, "JWKS refresh for issuer \"%s\" is throttled", issuer_.name.c_str());
      return false;
    }

    http_client http;
    const http_response response = http.fetch(uri, settings_.http);

    cache_.store(jwks_key_, uri, response.body, settings_.cache_ttl_seconds, settings_.max_stale_seconds);
    return true;
  }

 private:
  std::string fetch_json_cached(const std::string& key, const std::string& url, const std::string& slot,
                                const char* what) {
    const auto cached = cache_.lookup(key, url);

    if (cached.has_value() && cached->fresh) {
      elog(DEBUG1, "Using cached %s for issuer \"%s\"", what, issuer_.name.c_str());
      return cached->payload;
    }

    if (!cache_.try_acquire_refresh_slot(slot, settings_.refresh_interval_seconds)) {
      if (cached.has_value()) {
        elog(DEBUG1, "Using stale cached %s for issuer \"%s\"", what, issuer_.name.c_str());
        return cached->payload;
      }

      // Another backend is fetching right now. Wait for it to publish instead of
      // failing a burst of new connections, but never longer than the request
      // timeout (a dead refresher must not pin authentication).
      const auto waited = wait_for_payload(key, url);

      if (waited.has_value()) {
        return waited->payload;
      }

      throw std::runtime_error(std::string("no cached ") + what + " for issuer \"" + issuer_.name +
                               "\" and a concurrent refresh did not complete in time");
    }

    http_client http;

    try {
      const http_response response = http.fetch(url, settings_.http);

      if (!cache_.store(key, url, response.body, settings_.cache_ttl_seconds, settings_.max_stale_seconds)) {
        elog(COMMERROR, "Failed to cache %s for issuer \"%s\"", what, issuer_.name.c_str());
      }

      return response.body;
    } catch (const std::exception& ex) {
      if (cached.has_value()) {
        elog(COMMERROR, "Failed to refresh %s for issuer \"%s\", using cached copy: %s", what,
             issuer_.name.c_str(), ex.what());
        return cached->payload;
      }

      throw std::runtime_error(std::string("failed to fetch ") + what + " for issuer \"" + issuer_.name +
                               "\" from \"" + url + "\": " + ex.what());
    }
  }

  std::optional<pg::cached_payload> wait_for_payload(const std::string& key, const std::string& url) const {
    constexpr int poll_interval_us = 25 * 1000;
    const long budget_us = std::min<long>(settings_.http.request_timeout_seconds, 5L) * 1000 * 1000;
    long waited_us = 0;

    while (waited_us < budget_us) {
      if (InterruptPending) {
        return std::nullopt;
      }

      pg_usleep(poll_interval_us);
      waited_us += poll_interval_us;

      const auto cached = cache_.lookup(key, url);

      if (cached.has_value()) {
        elog(DEBUG1, "Picked up %s for issuer \"%s\" after waiting %ld ms", "JWKS", issuer_.name.c_str(),
             waited_us / 1000);
        return cached;
      }
    }

    return std::nullopt;
  }

  const issuer_config& issuer_;
  const jwks_settings& settings_;
  pg::http_cache& cache_;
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

bool refresh(const issuer_config& issuer, const jwks_settings& settings) {
  return store(issuer, settings).refresh();
}

}  // namespace jwks_store
