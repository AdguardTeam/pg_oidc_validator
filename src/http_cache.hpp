#pragma once

extern "C" {
#include "postgres.h"
#include "storage/lwlock.h"
#include "utils/elog.h"
}

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

#include "dshash_wrapper.hpp"
#include "pg_utils.hpp"

namespace pg {

// Monotonic request-start timestamp used for cache ordering. Microseconds
// distinguish two requests that start in the same second, and steady_clock is
// comparable across the backends of one server.
inline std::int64_t request_start_micros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// A single shared-memory cache entry. Entries are keyed by a short logical name
// (a URL for the single-issuer path, "jwks:<issuer>" for the multi-issuer path)
// and carry the URL they were fetched from, so that a configuration change
// cannot silently reuse an unrelated payload.
struct http_cache_entry {
  static constexpr size_t key_size_field = 1024;
  // Covers the longest configured JWKS URL.
  static constexpr size_t source_size = 1152;
  // Covers the largest response that http_options::max_response_bytes accepts.
  static constexpr size_t payload_size = std::size_t{64} * 1024;

  std::array<char, key_size_field> key;
  std::array<char, source_size> source;
  std::array<char, payload_size> payload;

  // Fresh entries may be served without any network access. Stale entries stay
  // usable until usable_until, but only when a refresh attempt fails.
  time_t fresh_until;
  time_t usable_until;
  // Monotonic start time of the request that produced this payload, in
  // microseconds. A later request must not be overwritten by an earlier one.
  std::int64_t request_started_at;
  // The payload was invalidated but the ordering metadata is kept, so that an
  // older in-flight response cannot repopulate the entry.
  bool tombstone;

  static constexpr auto compare = dshash_strcmp;
  static constexpr auto hash = dshash_strhash;
  static constexpr auto copy = dshash_strcpy;

  static const size_t key_size;
  static const size_t entry_size;
};

inline const size_t http_cache_entry::key_size = offsetof(http_cache_entry, source);
inline const size_t http_cache_entry::entry_size = sizeof(http_cache_entry);

struct cached_payload {
  std::string payload;
  bool fresh;
  std::int64_t request_started_at;
};

class http_cache {
 private:
  static constexpr size_t max_key_len = http_cache_entry::key_size_field - 1;
  static constexpr size_t max_source_len = http_cache_entry::source_size - 1;
  static constexpr size_t max_payload_len = http_cache_entry::payload_size - 1;
  static constexpr const char* shmem_name = "HttpCacheV3";
  static constexpr const char* tranche_name = "HttpCacheV3";

  std::optional<dshash<http_cache_entry>> cache_;

  http_cache() : cache_(std::nullopt) {}

  static http_cache& instance() {
    static http_cache inst;
    return inst;
  }

  template <size_t N>
  static void copy_string(std::array<char, N>& destination, const std::string& value) {
    std::strncpy(destination.data(), value.c_str(), N - 1);
    destination[N - 1] = '\0';
  }

 public:
  static http_cache& get_instance() { return instance(); }

  void attach() {
    if (cache_.has_value()) {
      return;
    }

    cache_ = dshash<http_cache_entry>::attach_shared(shmem_name, tranche_name);
  }

  void detach() { cache_.reset(); }

  // Single-issuer helpers: the key is the URL itself, and only fresh entries are
  // returned (this preserves the behavior of earlier releases).
  std::optional<std::string> get(const std::string& url) {
    const auto entry = lookup(url, url);

    if (!entry.has_value() || !entry->fresh) {
      return std::nullopt;
    }

    return entry->payload;
  }

  bool put(const std::string& url, const std::string& payload, int max_age_seconds,
           std::int64_t request_started_at = 0) {
    return store(url, url, payload, max_age_seconds, 0, request_started_at);
  }

  // Multi-issuer helpers.
  std::optional<cached_payload> lookup(const std::string& key, const std::string& source) {
    return pg_try([&]() -> std::optional<cached_payload> {
      if (!cache_.has_value()) {
        return std::nullopt;
      }

      if (key.length() > max_key_len) {
        elog(COMMERROR, "Cache key too long: %zu > %zu", key.length(), max_key_len);
        return std::nullopt;
      }

      const time_t now = time(nullptr);
      auto entry_ref = cache_->find(key.c_str(), false);

      if (!entry_ref.has_value() || entry_ref->get()->tombstone) {
        return std::nullopt;
      }

      if (now >= entry_ref->get()->usable_until) {
        return std::nullopt;
      }

      // A payload fetched from a different URL must never be reused.
      if (std::string_view(entry_ref->get()->source.data()) != source) {
        return std::nullopt;
      }

      return cached_payload{.payload = std::string(entry_ref->get()->payload.data()),
                            .fresh = now < entry_ref->get()->fresh_until,
                            .request_started_at = entry_ref->get()->request_started_at};
    });
  }

  // Returns false when the payload was not stored: it is too large, it is empty,
  // or a response from a later request is already cached.
  bool store(const std::string& key, const std::string& source, const std::string& payload, int fresh_seconds,
             int stale_seconds, std::int64_t request_started_at = 0) {
    return pg_try([&]() -> bool {
      if (!cache_.has_value()) {
        return false;
      }

      if (key.length() > max_key_len || source.length() > max_source_len) {
        elog(COMMERROR, "Cache key or source URL too long");
        return false;
      }

      if (payload.length() > max_payload_len) {
        elog(COMMERROR, "HTTP response too large for cache: %zu > %zu", payload.length(), max_payload_len);
        return false;
      }

      if (payload.empty()) {
        return false;
      }

      const time_t now = time(nullptr);
      const std::int64_t started = request_started_at == 0 ? request_start_micros() : request_started_at;
      const time_t fresh_until = now + std::max(fresh_seconds, 0);
      const time_t usable_until = fresh_until + std::max(stale_seconds, 0);

      auto [entry_ref, inserted] = cache_->find_or_insert(key.c_str());

      // Two fetches can overlap when the refresh slot expires before a slow
      // request finishes, or when a later request invalidated the entry. The
      // response of the request that started later must win. A new entry has
      // uninitialized storage, so only an existing entry can be compared.
      if (!inserted && std::string_view(entry_ref->source.data()) == source &&
          entry_ref->request_started_at > started) {
        elog(DEBUG1, "Ignoring a response that started before the cached one: %s", key.c_str());
        return false;
      }

      copy_string(entry_ref->key, key);
      copy_string(entry_ref->source, source);
      copy_string(entry_ref->payload, payload);
      entry_ref->fresh_until = fresh_until;
      entry_ref->usable_until = usable_until;
      entry_ref->request_started_at = started;
      entry_ref->tombstone = false;

      return true;
    });
  }

  // Invalidates the payload and keeps a tombstone with the ordering timestamp,
  // so that a response from an older in-flight request cannot store its stale
  // payload afterwards. A response that started later may replace the
  // tombstone.
  void invalidate(const std::string& key, const std::string& source, std::int64_t started) {
    pg_try([&]() {
      if (!cache_.has_value() || key.length() > max_key_len || source.length() > max_source_len) {
        return;
      }

      auto [entry_ref, inserted] = cache_->find_or_insert(key.c_str());

      if (!inserted && entry_ref->request_started_at > started) {
        return;
      }

      copy_string(entry_ref->key, key);
      copy_string(entry_ref->source, source);
      entry_ref->fresh_until = 0;
      entry_ref->usable_until = 0;
      entry_ref->request_started_at = started;
      entry_ref->tombstone = true;
    });
  }

  // Releases the refresh throttle after a response that must not be cached, so
  // that waiting backends can fetch the document themselves. The acquisition
  // time guards against deleting a slot that another backend acquired later.
  void release_refresh_slot(const std::string& key, std::int64_t acquired_at) {
    pg_try([&]() {
      if (!cache_.has_value() || key.length() > max_key_len) {
        return;
      }

      auto entry_ref = cache_->find(key.c_str(), true);

      if (entry_ref.has_value() && entry_ref->get()->request_started_at == acquired_at) {
        cache_->erase_locked(*entry_ref);
      }
    });
  }

  [[nodiscard]] bool refresh_slot_held(const std::string& key) {
    return pg_try([&]() -> bool {
      if (!cache_.has_value() || key.length() > max_key_len) {
        return false;
      }

      auto entry_ref = cache_->find(key.c_str(), false);

      if (!entry_ref.has_value()) {
        return false;
      }

      return time(nullptr) < entry_ref->get()->usable_until;
    });
  }

  std::optional<std::int64_t> try_acquire_refresh_slot(const std::string& key, int interval_seconds) {
    return pg_try([&]() -> std::optional<std::int64_t> {
      if (!cache_.has_value() || key.length() > max_key_len) {
        return std::nullopt;
      }

      const time_t now = time(nullptr);
      const std::int64_t started = request_start_micros();

      {
        auto entry_ref = cache_->find(key.c_str(), true);

        if (entry_ref.has_value()) {
          if (now < entry_ref->get()->usable_until) {
            return std::nullopt;
          }

          entry_ref->get()->usable_until = now + std::max(interval_seconds, 1);
          entry_ref->get()->request_started_at = started;
          entry_ref->get()->tombstone = false;
          return started;
        }
      }

      auto [entry_ref, inserted] = cache_->find_or_insert(key.c_str());

      if (!inserted) {
        return std::nullopt;
      }

      copy_string(entry_ref->key, key);
      copy_string(entry_ref->source, "");
      entry_ref->fresh_until = now;
      entry_ref->usable_until = now + std::max(interval_seconds, 1);
      entry_ref->request_started_at = started;
      entry_ref->tombstone = false;
      return started;
    });
  }
};

}  // namespace pg
