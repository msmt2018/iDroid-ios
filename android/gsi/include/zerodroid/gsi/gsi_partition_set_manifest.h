// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_descriptor.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

struct GsiPartitionManifestEntry {
  std::string partition_name;
  std::uint64_t image_size_bytes = 0;
  FilesystemFormat filesystem_format = FilesystemFormat::kUnknown;
  std::string sha256;
};

struct GsiPartitionManifestLimits {
  std::size_t maximum_entries = 5;
  std::size_t maximum_encoded_bytes = 2048;
};

class GsiPartitionSetManifest final {
 public:
  static constexpr std::uint32_t kVersion = 1;

  [[nodiscard]] static bool encode(
      const std::vector<GsiPartitionManifestEntry>& entries,
      std::string& output, std::string& error,
      GsiPartitionManifestLimits limits = {});

  [[nodiscard]] static bool decode(
      std::string_view input,
      std::vector<GsiPartitionManifestEntry>& entries,
      std::string& error,
      GsiPartitionManifestLimits limits = {});
};

}  // namespace zerodroid::gsi
