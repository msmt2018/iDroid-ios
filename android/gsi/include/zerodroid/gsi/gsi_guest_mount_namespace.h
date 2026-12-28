// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_mount_coordinator.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

struct GsiGuestResolvedPath final {
  std::string partition_name;
  std::string mount_point;
  std::string relative_path;
};

class GsiGuestMountNamespace final {
 public:
  GsiGuestMountNamespace() = default;

  [[nodiscard]] static std::optional<GsiGuestMountNamespace> create(
      const std::vector<GsiGuestMountedPartition>& mounted_partitions,
      std::string& error);

  [[nodiscard]] std::optional<GsiGuestResolvedPath> resolve(
      std::string_view guest_absolute_path, std::string& error) const;

  [[nodiscard]] bool contains_partition(
      std::string_view partition_name) const noexcept;

  [[nodiscard]] std::size_t partition_count() const noexcept;

 private:
  std::vector<GsiGuestMountedPartition> mounted_partitions_;
};

}  // namespace zerodroid::gsi
