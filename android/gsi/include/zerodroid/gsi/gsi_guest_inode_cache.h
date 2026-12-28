// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_file_access.h"

#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace zerodroid::gsi {

struct GsiGuestInodeIdentity final {
  std::uint64_t device = 0;
  std::uint64_t inode = 0;

  [[nodiscard]] bool operator==(
      const GsiGuestInodeIdentity& other) const noexcept = default;
};

struct GsiGuestInodeIdentityHash final {
  [[nodiscard]] std::size_t operator()(
      const GsiGuestInodeIdentity& identity) const noexcept;
};

class GsiGuestInodeCache final {
 public:
  explicit GsiGuestInodeCache(std::size_t capacity);
  ~GsiGuestInodeCache() = default;

  GsiGuestInodeCache(const GsiGuestInodeCache&) = delete;
  GsiGuestInodeCache& operator=(const GsiGuestInodeCache&) = delete;

  [[nodiscard]] std::optional<GsiGuestNodeMetadata> find(
      const GsiGuestInodeIdentity& identity);
  void insert(const GsiGuestNodeMetadata& metadata);
  [[nodiscard]] bool invalidate(const GsiGuestInodeIdentity& identity) noexcept;
  void clear() noexcept;
  [[nodiscard]] std::size_t size() const noexcept;
  [[nodiscard]] std::size_t capacity() const noexcept;

 private:
  struct CacheEntry final {
    GsiGuestInodeIdentity identity;
    GsiGuestNodeMetadata metadata;
  };

  using LruList = std::list<CacheEntry>;
  using Index = std::unordered_map<GsiGuestInodeIdentity, LruList::iterator,
                                   GsiGuestInodeIdentityHash>;

  const std::size_t capacity_;
  mutable std::mutex mutex_;
  LruList lru_;
  Index index_;
};

}  // namespace zerodroid::gsi
