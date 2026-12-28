// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_inode_cache.h"

#include <functional>
#include <stdexcept>
#include <utility>

namespace zerodroid::gsi {

std::size_t GsiGuestInodeIdentityHash::operator()(
    const GsiGuestInodeIdentity& identity) const noexcept {
  const std::size_t device_hash =
      std::hash<std::uint64_t>{}(identity.device);
  const std::size_t inode_hash =
      std::hash<std::uint64_t>{}(identity.inode);
  return device_hash ^ (inode_hash + static_cast<std::size_t>(0x9e3779b9U) +
                        (device_hash << 6U) + (device_hash >> 2U));
}

GsiGuestInodeCache::GsiGuestInodeCache(std::size_t capacity)
    : capacity_(capacity) {
  if (capacity_ == 0) {
    throw std::invalid_argument("Guest inode cache capacity must be positive");
  }
}

std::optional<GsiGuestNodeMetadata> GsiGuestInodeCache::find(
    const GsiGuestInodeIdentity& identity) {
  std::lock_guard lock(mutex_);
  const auto found = index_.find(identity);
  if (found == index_.end()) return std::nullopt;

  lru_.splice(lru_.begin(), lru_, found->second);
  return found->second->metadata;
}

void GsiGuestInodeCache::insert(const GsiGuestNodeMetadata& metadata) {
  const GsiGuestInodeIdentity identity{metadata.device, metadata.inode};
  std::lock_guard lock(mutex_);

  const auto found = index_.find(identity);
  if (found != index_.end()) {
    found->second->metadata = metadata;
    lru_.splice(lru_.begin(), lru_, found->second);
    return;
  }

  lru_.push_front(CacheEntry{identity, metadata});
  try {
    index_.emplace(identity, lru_.begin());
  } catch (...) {
    lru_.pop_front();
    throw;
  }

  if (lru_.size() > capacity_) {
    const auto& least_recent = lru_.back().identity;
    index_.erase(least_recent);
    lru_.pop_back();
  }
}

bool GsiGuestInodeCache::invalidate(
    const GsiGuestInodeIdentity& identity) noexcept {
  std::lock_guard lock(mutex_);
  const auto found = index_.find(identity);
  if (found == index_.end()) return false;
  lru_.erase(found->second);
  index_.erase(found);
  return true;
}

void GsiGuestInodeCache::clear() noexcept {
  std::lock_guard lock(mutex_);
  index_.clear();
  lru_.clear();
}

std::size_t GsiGuestInodeCache::size() const noexcept {
  std::lock_guard lock(mutex_);
  return index_.size();
}

std::size_t GsiGuestInodeCache::capacity() const noexcept {
  return capacity_;
}

}  // namespace zerodroid::gsi
