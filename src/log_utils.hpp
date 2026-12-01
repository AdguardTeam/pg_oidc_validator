#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace log_utils {

constexpr std::size_t default_max_length = 128;
constexpr unsigned char first_printable_ascii = 0x20;
constexpr unsigned char last_printable_ascii = 0x7e;

// Removes characters that could forge a log record and limits the length. Use it
// for every value that comes from a token, a JWKS document, or any other input
// that the administrator does not write by hand.
inline std::string sanitize(std::string_view value, std::size_t max_length = default_max_length) {
  std::string result;
  result.reserve(std::min(value.length(), max_length));

  for (const char c : value) {
    if (result.size() >= max_length) {
      result += "...";
      break;
    }

    result += (c > first_printable_ascii && c < last_printable_ascii) ? c : '?';
  }

  return result;
}

// Like sanitize(), but keeps the space character. Use it for a complete log
// message: spaces separate words and cannot forge a log record, while control
// characters still cannot start a new line.
inline std::string sanitize_message(std::string_view value, std::size_t max_length = default_max_length) {
  std::string result;
  result.reserve(std::min(value.length(), max_length));

  for (const char c : value) {
    if (result.size() >= max_length) {
      result += "...";
      break;
    }

    result += (c >= first_printable_ascii && c <= last_printable_ascii) ? c : '?';
  }

  return result;
}

}  // namespace log_utils
