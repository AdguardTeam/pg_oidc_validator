#pragma once

#include <cstdint>
#include <string>
#include <string_view>

enum class url_scheme : std::uint8_t { https, http, file, unsupported };

// Classifies a URL against the schemes the validator is willing to fetch.
url_scheme classify_url_scheme(std::string_view url);

// Converts an absolute filesystem path into a URL that libcurl accepts.
std::string normalize_fetch_url(const std::string& url);

// Returns the scheme without its "://" suffix, for diagnostics.
std::string url_scheme_name(std::string_view url);
