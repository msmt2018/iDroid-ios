// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_analyzer.h"

#include <optional>
#include <string>
#include <string_view>

namespace zerodroid::gsi {

struct GsiPartitionMetadataSources {
  const GsiMetadataSource* system = nullptr;
  const GsiMetadataSource* system_ext = nullptr;
  const GsiMetadataSource* product = nullptr;
  const GsiMetadataSource* vendor = nullptr;
  const GsiMetadataSource* odm = nullptr;
};

enum class GsiMetadataPartition {
  kSystem,
  kSystemExt,
  kProduct,
  kVendor,
  kOdm,
};

class PartitionedGsiMetadataSource final : public GsiMetadataSource {
 public:
  explicit PartitionedGsiMetadataSource(
      GsiPartitionMetadataSources sources) noexcept : sources_(sources) {}

  [[nodiscard]] std::optional<std::string> read_text_file(
      std::string_view absolute_path, std::size_t maximum_bytes,
      std::string& error) const override;

  [[nodiscard]] const GsiMetadataSource* partition(
      GsiMetadataPartition partition) const noexcept;

 private:
  GsiPartitionMetadataSources sources_;
};

}  // namespace zerodroid::gsi
