// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_file_access.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

class GsiGuestVfs final {
 public:
  explicit GsiGuestVfs(std::unique_ptr<GsiGuestFileAccess> file_access);

  GsiGuestVfs(const GsiGuestVfs&) = delete;
  GsiGuestVfs& operator=(const GsiGuestVfs&) = delete;
  GsiGuestVfs(GsiGuestVfs&&) noexcept = default;
  GsiGuestVfs& operator=(GsiGuestVfs&&) noexcept = default;

  [[nodiscard]] std::unique_ptr<GsiGuestFileHandle> open_file_read_only(
      std::string_view guest_absolute_path, std::string& error) const;

  [[nodiscard]] std::vector<GsiGuestDirectoryEntry> list_directory(
      std::string_view guest_absolute_path, std::string& error) const;

  [[nodiscard]] bool stat_path(std::string_view guest_absolute_path,
                               GsiGuestNodeMetadata& metadata,
                               std::string& error) const;

 private:
  std::unique_ptr<GsiGuestFileAccess> file_access_;
};

}  // namespace zerodroid::gsi
