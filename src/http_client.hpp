#pragma once

#include <curl/curl.h>

#include <optional>
#include <string>
#include <string_view>

#include "picojson_include.hpp"
#include "url_scheme.hpp"

struct http_options {
  // curl enforces both limits for the whole transfer.
  long connect_timeout_seconds = 5;
  long request_timeout_seconds = 10;
  // Guards against unbounded responses from a trusted but broken endpoint.
  size_t max_response_bytes = 64 * 1024;
  // JWKS retrieval and OIDC discovery are only allowed over plain HTTP when the
  // administrator explicitly opts in. HTTPS verification stays enabled either way.
  bool allow_insecure_http = false;
  // PEM bundle used as the trusted CA for HTTPS. Empty means the libcurl/OpenSSL
  // default trust store.
  std::string ca_bundle;
};

// Result of a successful HTTP (or file://) fetch.
struct http_response {
  std::string body;
  std::optional<int> max_age_seconds;  // Parsed from the Cache-Control header
};

// Sets the CA bundle used by subsequent fetches in this backend. Called from the
// module when the configuration is read.
void set_trusted_ca_bundle(const std::string& path);

class http_client {
 public:
  http_client();
  ~http_client();

  http_client(const http_client&) = delete;
  http_client& operator=(const http_client&) = delete;

  http_client(http_client&&) = default;
  http_client& operator=(http_client&&) = default;

  // Cached GET used by the single-issuer discovery path. Caching honors the
  // origin's Cache-Control: max-age and the shared-memory cache.
  picojson::value get_json(const std::string& url);

  // Uncached GET. The caller owns caching decisions.
  http_response fetch(const std::string& url, const http_options& options);

 private:
  void* curl;

  static std::size_t write_callback(char* contents, std::size_t size, std::size_t nmemb, void* userdata);
  static std::size_t header_callback(char* buffer, std::size_t size, std::size_t nitems, void* userdata);
  static int progress_callback(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal,
                               curl_off_t ulnow);

  static std::optional<int> parse_cache_control(std::string_view header);
};
