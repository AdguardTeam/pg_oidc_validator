#include "url_scheme.hpp"

#include <string>

namespace {

bool is_absolute_path(std::string_view url) { return url.starts_with('/'); }

}  // namespace

url_scheme classify_url_scheme(std::string_view url) {
  if (url.starts_with("https://")) {
    return url_scheme::https;
  }

  if (url.starts_with("http://")) {
    return url_scheme::http;
  }

  if (url.starts_with("file://") || is_absolute_path(url)) {
    return url_scheme::file;
  }

  return url_scheme::unsupported;
}

std::string normalize_fetch_url(const std::string& url) {
  if (is_absolute_path(url)) {
    return "file://" + url;
  }

  return url;
}

std::string url_scheme_name(std::string_view url) {
  const auto pos = url.find("://");

  if (pos == std::string_view::npos) {
    return std::string(url);
  }

  return std::string(url.substr(0, pos));
}
