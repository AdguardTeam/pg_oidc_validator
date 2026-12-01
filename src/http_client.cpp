#include "http_client.hpp"

#include <mutex>

#include "http_cache.hpp"
#include "pg_utils.hpp"

extern "C" {
#include "miscadmin.h"
#include "postgres.h"
#include "utils/elog.h"
}

#include <cassert>
#include <charconv>
#include <regex>
#include <string_view>

namespace {

constexpr const char* user_agent = "pg_oidc_validator";
constexpr long discovery_connect_timeout_seconds = 10;
constexpr long discovery_request_timeout_seconds = 30;

// Set once per backend from pg_oidc_validator.ca_bundle before the first fetch.
std::string trusted_ca_bundle;

struct download_state {
  std::string body;
  size_t max_bytes;
  bool overflow;
  bool interrupted;
};

struct header_state {
  std::optional<int> max_age_seconds;
  bool cache_forbidden = false;
};

void global_init() {
  static std::once_flag flag;
  std::call_once(flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

CURL* make_curl_handle() {
  global_init();
  return curl_easy_init();
}

}  // namespace

void set_trusted_ca_bundle(const std::string& path) { trusted_ca_bundle = path; }

http_client::http_client() : curl(make_curl_handle()) {
  if (curl == nullptr) {
    throw std::runtime_error("Failed to initialize libcurl");
  }
}

http_client::~http_client() {
  if (curl != nullptr) {
    curl_easy_cleanup(curl);
  }
}

std::size_t http_client::write_callback(char* contents, std::size_t size, std::size_t nmemb, void* userdata) {
  auto* state = static_cast<download_state*>(userdata);
  const size_t total_size = size * nmemb;

  if (state->body.size() + total_size > state->max_bytes) {
    state->overflow = true;
    return 0;
  }

  state->body.append(contents, total_size);
  return total_size;
}

std::size_t http_client::header_callback(char* buffer, std::size_t size, std::size_t nitems, void* userdata) {
  // Per curl documentation, size is always 1
  assert(size == 1);

  auto* state = static_cast<header_state*>(userdata);
  const std::string_view header(buffer, nitems);

  if (http_client::is_cache_forbidden(header)) {
    state->cache_forbidden = true;
  } else if (const auto max_age = http_client::parse_cache_control(header)) {
    state->max_age_seconds = max_age;
  }

  return nitems;
}

int http_client::progress_callback(void* clientp, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/, curl_off_t /*ultotal*/,
                                   curl_off_t /*ulnow*/) {
  auto* state = static_cast<download_state*>(clientp);

  // Abort the transfer instead of longjmp-ing out of libcurl frames. The caller
  // turns this into a normal authentication failure.
  if (InterruptPending != 0) {
    state->interrupted = true;
    return 1;
  }

  return 0;
}

bool http_client::is_cache_forbidden(std::string_view header) {
  // no-store and no-cache override max-age, including on a combined header line
  static const std::regex forbidden_regex(R"(^cache-control:.*\bno-(store|cache)\b)", std::regex_constants::icase);

  std::string header_str(header);
  return std::regex_search(header_str, forbidden_regex);
}

std::optional<int> http_client::parse_cache_control(std::string_view header) {
  // Parse "Cache-Control: max-age=3600" or similar

  static const std::regex cache_control_regex(R"(^cache-control:.*max-age\s*=\s*(\d+))", std::regex_constants::icase);

  std::string header_str(header);
  std::smatch match{};

  if (std::regex_search(header_str, match, cache_control_regex) && match.size() > 1) {
    const std::string& matched_digits = match[1].str();
    int value = 0;
    const char* begin = matched_digits.data();
    const char* end = &matched_digits[matched_digits.size()];
    auto [ptr, ec] = std::from_chars(begin, end, value);
    (void)ptr;

    if (ec == std::errc()) {
      return value;
    }
  }

  return std::nullopt;
}

http_response http_client::fetch(const std::string& url, const http_options& options) {
  const auto scheme = classify_url_scheme(url);

  switch (scheme) {
    case url_scheme::https:
    case url_scheme::file:
      break;
    case url_scheme::http:
      if (!options.allow_insecure_http) {
        throw std::runtime_error("refusing to fetch over plain HTTP: " + std::string(url_scheme_name(url)) +
                                 " (set pg_oidc_validator.allow_insecure_http to permit this)");
      }
      break;
    case url_scheme::unsupported:
      throw std::runtime_error("unsupported URL scheme: " + std::string(url_scheme_name(url)));
  }

  const std::string fetch_url = normalize_fetch_url(url);

  download_state download{.body = {}, .max_bytes = options.max_response_bytes, .overflow = false, .interrupted = false};
  header_state header{.max_age_seconds = std::nullopt};

  curl_easy_setopt(curl, CURLOPT_URL, fetch_url.c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &download);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_callback);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header);
  curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(options.max_response_bytes));
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, options.connect_timeout_seconds);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, options.request_timeout_seconds);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &download);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

  if (!options.ca_bundle.empty()) {
    curl_easy_setopt(curl, CURLOPT_CAINFO, options.ca_bundle.c_str());
  }

  // Do not let a redirect or a crafted URL switch libcurl to a protocol we do
  // not expect to speak.
#if LIBCURL_VERSION_NUM >= 0x075500
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, options.allow_insecure_http ? "https,http,file" : "https,file");
#else
  const long protocols = options.allow_insecure_http ? (CURLPROTO_HTTPS | CURLPROTO_HTTP | CURLPROTO_FILE)
                                                     : (CURLPROTO_HTTPS | CURLPROTO_FILE);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS, protocols);
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, protocols);
#endif

  CURLcode res = curl_easy_perform(curl);

  if (download.interrupted) {
    throw std::runtime_error("HTTP request was interrupted");
  }

  if (download.overflow) {
    throw std::runtime_error("HTTP response exceeded the size limit");
  }

  if (res != CURLE_OK) {
    throw std::runtime_error("HTTP request failed: " + std::string(curl_easy_strerror(res)));
  }

  long response_code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);

  // file:// transfers report no status code.
  static constexpr auto http_ok = 200;
  if (response_code != 0 && response_code != http_ok) {
    throw std::runtime_error("HTTP request returned status code: " + std::to_string(response_code));
  }

  return http_response{.body = std::move(download.body),
                       .max_age_seconds = header.max_age_seconds,
                       .cache_forbidden = header.cache_forbidden};
}

picojson::value http_client::get_json(const std::string& url) {
  pg::http_cache& cache = pg::http_cache::get_instance();

  if (auto cached_json = cache.get(url)) {
    picojson::value json_result;
    std::string parse_error = picojson::parse(json_result, *cached_json);

    if (parse_error.empty()) {
      pg::pg_try([&]() { elog(DEBUG1, "HTTP cache hit for URL: %s", url.c_str()); });
      return json_result;
    }

    pg::pg_try([&]() { elog(WARNING, "Cached JSON parsing failed, refetching: %s", parse_error.c_str()); });
    // Fall through to fetch fresh data
  }

  pg::pg_try([&]() { elog(DEBUG1, "HTTP cache miss for URL: %s", url.c_str()); });

  http_options options;
  // The single-issuer path historically accepted any URL scheme that libcurl
  // supported and used a longer timeout; keep that behavior for compatibility.
  options.connect_timeout_seconds = discovery_connect_timeout_seconds;
  options.request_timeout_seconds = discovery_request_timeout_seconds;
  options.allow_insecure_http = true;
  options.ca_bundle = trusted_ca_bundle;

  const std::int64_t started = pg::request_start_micros();
  const http_response response = fetch(url, options);

  picojson::value json_result;
  std::string parse_error = picojson::parse(json_result, response.body);

  if (!parse_error.empty()) {
    throw std::runtime_error("JSON parsing failed: " + parse_error);
  }

  pg::pg_try([&]() {
    if (response.cache_forbidden) {
      // Drop an older cached copy; a response from an older in-flight request
      // must not repopulate it.
      cache.invalidate(url, url, started);
      elog(DEBUG2, "Not caching response (Cache-Control forbids it): %s", url.c_str());
    } else if (response.max_age_seconds.has_value() && response.max_age_seconds.value() > 0) {
      bool cached = cache.put(url, response.body, response.max_age_seconds.value(), started);
      if (cached) {
        elog(DEBUG1, "Cached HTTP response for %d seconds: %s", response.max_age_seconds.value(), url.c_str());
      }
    } else {
      elog(DEBUG2, "Not caching response (no valid Cache-Control): %s", url.c_str());
    }
  });

  return json_result;
}
