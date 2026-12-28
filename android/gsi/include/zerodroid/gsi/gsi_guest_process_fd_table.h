// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_vfs.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace zerodroid::gsi {

enum class GsiGuestFdFlag : std::uint32_t {
  kNone = 0,
  kCloseOnExec = 1U << 0U,
};

enum class GsiGuestFdKind { kRegularFile, kDirectory };

struct GsiGuestFdStat final {
  GsiGuestFdKind kind = GsiGuestFdKind::kRegularFile;
  std::uint64_t directory_entries_read = 0;
  int descriptor = -1;
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
  bool close_on_exec = false;
};

class GsiGuestProcessFdTable final {
 public:
  explicit GsiGuestProcessFdTable(std::shared_ptr<GsiGuestVfs> vfs,
                                  int minimum_descriptor = 3);
  ~GsiGuestProcessFdTable();

  GsiGuestProcessFdTable(const GsiGuestProcessFdTable&) = delete;
  GsiGuestProcessFdTable& operator=(const GsiGuestProcessFdTable&) = delete;

  [[nodiscard]] int open_directory(std::string_view guest_path,
                                    GsiGuestFdFlag flags,
                                    std::string& error);
  [[nodiscard]] bool read_directory(
      int descriptor, std::optional<GsiGuestDirectoryEntry>& entry,
      std::string& error);
  [[nodiscard]] int open_read_only(std::string_view guest_path,
                                   GsiGuestFdFlag flags,
                                   std::string& error);
  [[nodiscard]] std::size_t read(int descriptor, void* destination,
                                 std::size_t length, std::string& error);
  [[nodiscard]] std::size_t pread(int descriptor, void* destination,
                                  std::size_t length, std::uint64_t offset,
                                  std::string& error);
  [[nodiscard]] bool seek(int descriptor, std::int64_t offset, int whence,
                          std::uint64_t& result, std::string& error);
  [[nodiscard]] int duplicate(int descriptor, GsiGuestFdFlag flags,
                              std::string& error);
  [[nodiscard]] bool duplicate_to(int source, int target,
                                  std::string& error);
  [[nodiscard]] bool close(int descriptor, std::string& error);
  [[nodiscard]] std::size_t close_on_exec() noexcept;
  void close_all() noexcept;
  [[nodiscard]] bool get_stat(int descriptor, GsiGuestFdStat& output,
                              std::string& error) const;
  [[nodiscard]] std::size_t size() const noexcept;

 private:
  struct OpenFileDescription final {
    explicit OpenFileDescription(
        std::shared_ptr<GsiGuestFileHandle> file_handle) noexcept;
    explicit OpenFileDescription(
        std::shared_ptr<GsiGuestDirectoryHandle> directory_handle) noexcept;

    std::shared_ptr<GsiGuestFileHandle> file;
    std::shared_ptr<GsiGuestDirectoryHandle> directory;
    mutable std::mutex mutex;
    std::uint64_t offset = 0;
  };

  struct DescriptorEntry final {
    std::shared_ptr<OpenFileDescription> description;
    bool close_on_exec = false;
  };

  [[nodiscard]] int allocate_descriptor_locked() const noexcept;
  [[nodiscard]] bool lookup(
      int descriptor, std::shared_ptr<OpenFileDescription>& output,
      std::string& error) const;

  std::shared_ptr<GsiGuestVfs> vfs_;
  const int minimum_descriptor_;
  mutable std::mutex mutex_;
  std::unordered_map<int, DescriptorEntry> descriptors_;
};

}  // namespace zerodroid::gsi
