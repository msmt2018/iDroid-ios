// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_dentry_cache.h"
#include "zerodroid/gsi/gsi_guest_file_access.h"
#include "zerodroid/gsi/gsi_guest_inode_cache.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

struct GsiGuestVfsCacheSizes final {
  std::size_t dentries = 0;
  std::size_t inodes = 0;
};

class GsiGuestVfs final {
 public:
  explicit GsiGuestVfs(std::unique_ptr<GsiGuestFileAccess> file_access,
                       std::uint64_t mount_instance = 0,
                       std::size_t dentry_cache_capacity = 4096,
                       std::size_t inode_cache_capacity = 4096);
  GsiGuestVfs(const GsiGuestVfs&) = delete;
  GsiGuestVfs& operator=(const GsiGuestVfs&) = delete;
  GsiGuestVfs(GsiGuestVfs&&) = delete;
  GsiGuestVfs& operator=(GsiGuestVfs&&) = delete;

  [[nodiscard]] std::unique_ptr<GsiGuestDirectoryHandle> open_directory(
      std::string_view guest_absolute_path, std::string& error) const;
  [[nodiscard]] std::unique_ptr<GsiGuestFileHandle> open_file_read_only(
      std::string_view guest_absolute_path, std::string& error) const;
  [[nodiscard]] std::vector<GsiGuestDirectoryEntry> list_directory(
      std::string_view guest_absolute_path, std::string& error) const;
  [[nodiscard]] bool stat_path(std::string_view guest_absolute_path,
                               GsiGuestNodeMetadata& metadata,
                               std::string& error) const;
  [[nodiscard]] std::size_t invalidate_directory_entries(
      std::string_view guest_absolute_path, std::string& error) const;
  void clear_metadata_caches() noexcept;
  [[nodiscard]] GsiGuestVfsCacheSizes metadata_cache_sizes() const noexcept;
  [[nodiscard]] std::uint64_t mount_instance() const noexcept;

 private:
  void cache_lookup(const GsiGuestNodeLookup& lookup) const;

  std::unique_ptr<GsiGuestFileAccess> file_access_;
  const std::uint64_t mount_instance_;
  mutable GsiGuestDentryCache dentry_cache_;
  mutable GsiGuestInodeCache inode_cache_;
};

}  // namespace zerodroid::gsi
