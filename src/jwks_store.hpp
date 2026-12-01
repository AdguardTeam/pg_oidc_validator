#pragma once

#include <string>
#include <vector>

#include "http_client.hpp"
#include "issuer_config.hpp"
#include "jwk_verify.hpp"

namespace jwks_defaults {

constexpr int cache_ttl = 600;
constexpr int max_stale = 3600;
constexpr int refresh_interval = 30;

}  // namespace jwks_defaults

struct jwks_settings {
  int cache_ttl_seconds = jwks_defaults::cache_ttl;
  int max_stale_seconds = jwks_defaults::max_stale;
  int refresh_interval_seconds = jwks_defaults::refresh_interval;
  http_options http;
};

// Issuer-scoped JWKS retrieval backed by the shared-memory HTTP cache.
//
// Keys are cached per issuer name and carry the URL they were fetched from, so
// two issuers never share key material even when they publish the same
// identifiers. Failures do not extend a cache entry; a stale key set stays
// usable only until its configured bound expires.
namespace jwks_store {

std::vector<signing_key> load(const issuer_config& issuer, const jwks_settings& settings);

// Forces a fetch of the issuer's JWKS. Returns false when a refresh happened too
// recently (or another backend is refreshing right now).
bool refresh(const issuer_config& issuer, const jwks_settings& settings);

}  // namespace jwks_store
