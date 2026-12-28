// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_vfs.h"

#include <atomic>
#include <stdexcept>
#include <utility>

namespace zerodroid::gsi {
namespace {
std::uint64_t next_mount_instance() noexcept {
  static std::atomic<std::uint64_t> next{1};
  std::uint64_t value = next.fetch_add(1, std::memory_order_relaxed);
  if (value == 0) value = next.fetch_add(1, std::memory_order_relaxed);
  return value;
}
bool same_metadata(const GsiGuestNodeMetadata& a,
                   const GsiGuestNodeMetadata& b) noexcept {
  return a.type == b.type && a.device == b.device && a.inode == b.inode &&
         a.mode == b.mode && a.user_id == b.user_id &&
         a.group_id == b.group_id && a.link_count == b.link_count &&
         a.size == b.size && a.modified_seconds == b.modified_seconds;
}
}  // namespace

GsiGuestVfs::GsiGuestVfs(std::unique_ptr<GsiGuestFileAccess> file_access,
                         std::uint64_t mount_instance,
                         std::size_t dentry_cache_capacity,
                         std::size_t inode_cache_capacity)
    : file_access_(std::move(file_access)),
      mount_instance_(mount_instance == 0 ? next_mount_instance() : mount_instance),
      dentry_cache_(dentry_cache_capacity),
      inode_cache_(inode_cache_capacity) {
  if (!file_access_) throw std::invalid_argument("Guest VFS requires a file-access boundary");
}
std::unique_ptr<GsiGuestDirectoryHandle> GsiGuestVfs::open_directory(
    std::string_view path, std::string& error) const {
  return file_access_->open_directory(path, error);
}
std::unique_ptr<GsiGuestFileHandle> GsiGuestVfs::open_file_read_only(
    std::string_view path, std::string& error) const {
  return file_access_->open_read_only(path, error);
}
std::vector<GsiGuestDirectoryEntry> GsiGuestVfs::list_directory(
    std::string_view path, std::string& error) const {
  auto entries = file_access_->list_directory(path, error);
  if (!error.empty()) return {};

  std::string child_path(path);
  if (child_path.empty() || child_path.back() != '/') child_path.push_back('/');
  for (auto& entry : entries) {
    const std::size_t base_size = child_path.size();
    child_path.append(entry.name);
    GsiGuestNodeLookup lookup;
    if (!file_access_->stat_path_with_parent(child_path, lookup, error)) {
      return {};
    }
    cache_lookup(lookup);
    entry.type = lookup.metadata.type;
    entry.size = lookup.metadata.size;
    child_path.resize(base_size);
  }
  error.clear();
  return entries;
}
void GsiGuestVfs::cache_lookup(const GsiGuestNodeLookup& lookup) const {
  const GsiGuestInodeIdentity identity{lookup.metadata.device,
                                       lookup.metadata.inode};
  const auto inode_hit = inode_cache_.find(identity);
  if (!inode_hit || !same_metadata(*inode_hit, lookup.metadata)) {
    inode_cache_.insert(lookup.metadata);
  }
  if (lookup.parent) {
    const GsiGuestDentryKey key{mount_instance_, lookup.parent->device,
                                lookup.parent->inode, lookup.name};
    const auto hit = dentry_cache_.find(key);
    if (!hit || !hit->metadata ||
        !same_metadata(*hit->metadata, lookup.metadata)) {
      dentry_cache_.insert_positive(key, lookup.metadata);
    }
  }
}
bool GsiGuestVfs::stat_path(std::string_view path,
                            GsiGuestNodeMetadata& metadata,
                            std::string& error) const {
  GsiGuestNodeLookup lookup;
  if (!file_access_->stat_path_with_parent(path, lookup, error)) return false;
  metadata = lookup.metadata;
  cache_lookup(lookup);
  error.clear();
  return true;
}
std::size_t GsiGuestVfs::invalidate_directory_entries(
    std::string_view path, std::string& error) const {
  GsiGuestNodeMetadata metadata;
  if (!file_access_->stat_path(path, metadata, error)) return 0;
  if (metadata.type != GsiGuestDirectoryEntryType::kDirectory) {
    error = "Guest dentry invalidation target is not a directory";
    return 0;
  }
  const std::size_t removed = dentry_cache_.invalidate_parent(
      mount_instance_, metadata.device, metadata.inode);
  error.clear();
  return removed;
}
void GsiGuestVfs::clear_metadata_caches() noexcept {
  dentry_cache_.clear();
  inode_cache_.clear();
}
GsiGuestVfsCacheSizes GsiGuestVfs::metadata_cache_sizes() const noexcept {
  return {dentry_cache_.size(), inode_cache_.size()};
}
std::uint64_t GsiGuestVfs::mount_instance() const noexcept {
  return mount_instance_;
}
}  // namespace zerodroid::gsi
