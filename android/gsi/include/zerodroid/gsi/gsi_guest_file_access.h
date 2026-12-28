// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_mount_namespace.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

enum class GsiGuestDirectoryEntryType {
  kRegularFile,
  kDirectory,
  kSymbolicLink,
  kOther,
};

struct GsiGuestDirectoryEntry final {
  std::string name;
  GsiGuestDirectoryEntryType type = GsiGuestDirectoryEntryType::kOther;
  std::uint64_t size = 0;
};

struct GsiGuestNodeMetadata final {
  GsiGuestDirectoryEntryType type = GsiGuestDirectoryEntryType::kOther;
  std::uint64_t device = 0;
  std::uint64_t inode = 0;
  std::uint32_t mode = 0;
  std::uint32_t user_id = 0;
  std::uint32_t group_id = 0;
  std::uint64_t link_count = 0;
  std::uint64_t size = 0;
  std::int64_t modified_seconds = 0;
};

struct GsiGuestParentIdentity final {
  std::uint64_t device = 0;
  std::uint64_t inode = 0;
};

struct GsiGuestNodeLookup final {
  GsiGuestNodeMetadata metadata;
  std::optional<GsiGuestParentIdentity> parent;
  std::string name;
};

struct GsiGuestPartitionRoot final {
  std::string partition_name;
  int directory_fd = -1;
};

class GsiGuestFileHandle final {
 public:
  explicit GsiGuestFileHandle(int fd, std::uint64_t size) noexcept;
  ~GsiGuestFileHandle();

  GsiGuestFileHandle(const GsiGuestFileHandle&) = delete;
  GsiGuestFileHandle& operator=(const GsiGuestFileHandle&) = delete;
  GsiGuestFileHandle(GsiGuestFileHandle&& other) noexcept;
  GsiGuestFileHandle& operator=(GsiGuestFileHandle&& other) noexcept;

  [[nodiscard]] std::uint64_t size() const noexcept;
  [[nodiscard]] bool read_at(std::uint64_t offset, void* destination,
                             std::size_t length, std::string& error) const;
  [[nodiscard]] bool valid() const noexcept;

 private:
  int fd_ = -1;
  std::uint64_t size_ = 0;
};

class GsiGuestDirectoryHandle final {
 public:
  explicit GsiGuestDirectoryHandle(void* directory) noexcept;
  ~GsiGuestDirectoryHandle();
  GsiGuestDirectoryHandle(const GsiGuestDirectoryHandle&) = delete;
  GsiGuestDirectoryHandle& operator=(const GsiGuestDirectoryHandle&) = delete;
  [[nodiscard]] bool read_next(std::optional<GsiGuestDirectoryEntry>& entry,
                               std::string& error);
  [[nodiscard]] bool valid() const noexcept;
  [[nodiscard]] std::size_t entries_read() const;

 private:
  void* directory_ = nullptr;
  std::size_t entries_read_ = 0;
  mutable std::mutex mutex_;
};

class GsiGuestFileAccess final {
 public:
  GsiGuestFileAccess() = default;
  ~GsiGuestFileAccess() = default;

  GsiGuestFileAccess(const GsiGuestFileAccess&) = delete;
  GsiGuestFileAccess& operator=(const GsiGuestFileAccess&) = delete;
  GsiGuestFileAccess(GsiGuestFileAccess&&) noexcept = default;
  GsiGuestFileAccess& operator=(GsiGuestFileAccess&&) noexcept = default;

  [[nodiscard]] static std::unique_ptr<GsiGuestFileAccess> create(
      GsiGuestMountNamespace guest_namespace,
      const std::vector<GsiGuestPartitionRoot>& partition_roots,
      std::string& error);

  [[nodiscard]] std::unique_ptr<GsiGuestFileHandle> open_read_only(
      std::string_view guest_absolute_path, std::string& error) const;

  [[nodiscard]] std::unique_ptr<GsiGuestDirectoryHandle> open_directory(
      std::string_view guest_absolute_path, std::string& error) const;

  [[nodiscard]] std::vector<GsiGuestDirectoryEntry> list_directory(
      std::string_view guest_absolute_path, std::string& error) const;

  [[nodiscard]] bool stat_path(std::string_view guest_absolute_path,
                               GsiGuestNodeMetadata& metadata,
                               std::string& error) const;

  [[nodiscard]] bool stat_path_with_parent(
      std::string_view guest_absolute_path, GsiGuestNodeLookup& lookup,
      std::string& error) const;

  [[nodiscard]] std::size_t partition_count() const noexcept;

 private:
  struct Root final {
    int fd = -1;
    Root() = default;
    explicit Root(int value) noexcept : fd(value) {}
    ~Root();
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;
    Root(Root&& other) noexcept;
    Root& operator=(Root&& other) noexcept;
  };

  GsiGuestMountNamespace namespace_;
  std::map<std::string, Root, std::less<>> roots_;
};

}  // namespace zerodroid::gsi
