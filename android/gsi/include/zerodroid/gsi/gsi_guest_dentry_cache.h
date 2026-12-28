// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_file_access.h"

#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace zerodroid::gsi {

struct GsiGuestDentryKey final {
  std::uint64_t mount_instance = 0;
  std::uint64_t parent_device = 0;
  std::uint64_t parent_inode = 0;
  std::string name;

  [[nodiscard]] bool operator==(const GsiGuestDentryKey& other) const noexcept = default;
};

struct GsiGuestDentryKeyHash final {
  [[nodiscard]] std::size_t operator()(const GsiGuestDentryKey& key) const noexcept;
};

struct GsiGuestDentryValue final {
  // A disengaged metadata value is a cached negative lookup.
  std::optional<GsiGuestNodeMetadata> metadata;
};

class GsiGuestDentryCache final {
 public:
  explicit GsiGuestDentryCache(std::size_t capacity);
  ~GsiGuestDentryCache() = default;

  GsiGuestDentryCache(const GsiGuestDentryCache&) = delete;
  GsiGuestDentryCache& operator=(const GsiGuestDentryCache&) = delete;

  // Returns nullopt on a cache miss; a value with null metadata is a negative hit.
  [[nodiscard]] std::optional<GsiGuestDentryValue> find(const GsiGuestDentryKey& key);
  void insert_positive(const GsiGuestDentryKey& key,
                       const GsiGuestNodeMetadata& metadata);
  void insert_negative(const GsiGuestDentryKey& key);
  [[nodiscard]] bool invalidate(const GsiGuestDentryKey& key) noexcept;
  [[nodiscard]] std::size_t invalidate_parent(std::uint64_t mount_instance,
                                               std::uint64_t parent_device,
                                               std::uint64_t parent_inode) noexcept;
  void clear() noexcept;
  [[nodiscard]] std::size_t size() const noexcept;
  [[nodiscard]] std::size_t capacity() const noexcept;

 private:
  struct CacheEntry final {
    GsiGuestDentryKey key;
    GsiGuestDentryValue value;
  };

  using LruList = std::list<CacheEntry>;
  using Index = std::unordered_map<GsiGuestDentryKey, LruList::iterator,
                                   GsiGuestDentryKeyHash>;

  static void validate_key(const GsiGuestDentryKey& key);
  void insert_or_assign(const GsiGuestDentryKey& key, GsiGuestDentryValue value);

  const std::size_t capacity_;
  mutable std::mutex mutex_;
  LruList lru_;
  Index index_;
};

}  // namespace zerodroid::gsi
