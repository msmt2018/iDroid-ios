// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_dentry_cache.h"

#include <functional>
#include <stdexcept>
#include <utility>

namespace zerodroid::gsi {
namespace {

std::size_t combine_hash(std::size_t seed, std::size_t value) noexcept {
  return seed ^ (value + static_cast<std::size_t>(0x9e3779b9U) +
                 (seed << 6U) + (seed >> 2U));
}

}  // namespace

std::size_t GsiGuestDentryKeyHash::operator()(
    const GsiGuestDentryKey& key) const noexcept {
  std::size_t result = std::hash<std::uint64_t>{}(key.mount_instance);
  result = combine_hash(result, std::hash<std::uint64_t>{}(key.parent_device));
  result = combine_hash(result, std::hash<std::uint64_t>{}(key.parent_inode));
  return combine_hash(result, std::hash<std::string>{}(key.name));
}

GsiGuestDentryCache::GsiGuestDentryCache(std::size_t capacity)
    : capacity_(capacity) {
  if (capacity_ == 0) {
    throw std::invalid_argument("Guest dentry cache capacity must be positive");
  }
}

void GsiGuestDentryCache::validate_key(const GsiGuestDentryKey& key) {
  if (key.mount_instance == 0) {
    throw std::invalid_argument("Guest dentry mount instance must be non-zero");
  }
  if (key.name.empty() || key.name == "." || key.name == ".." ||
      key.name.find('/') != std::string::npos ||
      key.name.find('\\') != std::string::npos ||
      key.name.find('\0') != std::string::npos) {
    throw std::invalid_argument("Guest dentry name must be one safe path component");
  }
}

std::optional<GsiGuestDentryValue> GsiGuestDentryCache::find(
    const GsiGuestDentryKey& key) {
  validate_key(key);
  std::lock_guard lock(mutex_);
  const auto found = index_.find(key);
  if (found == index_.end()) return std::nullopt;
  lru_.splice(lru_.begin(), lru_, found->second);
  return found->second->value;
}

void GsiGuestDentryCache::insert_or_assign(const GsiGuestDentryKey& key,
                                            GsiGuestDentryValue value) {
  validate_key(key);
  std::lock_guard lock(mutex_);

  const auto found = index_.find(key);
  if (found != index_.end()) {
    found->second->value = std::move(value);
    lru_.splice(lru_.begin(), lru_, found->second);
    return;
  }

  lru_.push_front(CacheEntry{key, std::move(value)});
  try {
    index_.emplace(lru_.front().key, lru_.begin());
  } catch (...) {
    lru_.pop_front();
    throw;
  }

  if (lru_.size() > capacity_) {
    index_.erase(lru_.back().key);
    lru_.pop_back();
  }
}

void GsiGuestDentryCache::insert_positive(
    const GsiGuestDentryKey& key, const GsiGuestNodeMetadata& metadata) {
  insert_or_assign(key, GsiGuestDentryValue{metadata});
}

void GsiGuestDentryCache::insert_negative(const GsiGuestDentryKey& key) {
  insert_or_assign(key, GsiGuestDentryValue{std::nullopt});
}

bool GsiGuestDentryCache::invalidate(const GsiGuestDentryKey& key) noexcept {
  std::lock_guard lock(mutex_);
  const auto found = index_.find(key);
  if (found == index_.end()) return false;
  lru_.erase(found->second);
  index_.erase(found);
  return true;
}

std::size_t GsiGuestDentryCache::invalidate_parent(
    std::uint64_t mount_instance, std::uint64_t parent_device,
    std::uint64_t parent_inode) noexcept {
  std::lock_guard lock(mutex_);
  std::size_t removed = 0;
  for (auto iterator = lru_.begin(); iterator != lru_.end();) {
    const auto& key = iterator->key;
    if (key.mount_instance == mount_instance &&
        key.parent_device == parent_device &&
        key.parent_inode == parent_inode) {
      index_.erase(key);
      iterator = lru_.erase(iterator);
      ++removed;
    } else {
      ++iterator;
    }
  }
  return removed;
}

void GsiGuestDentryCache::clear() noexcept {
  std::lock_guard lock(mutex_);
  index_.clear();
  lru_.clear();
}

std::size_t GsiGuestDentryCache::size() const noexcept {
  std::lock_guard lock(mutex_);
  return index_.size();
}

std::size_t GsiGuestDentryCache::capacity() const noexcept {
  return capacity_;
}

}  // namespace zerodroid::gsi
