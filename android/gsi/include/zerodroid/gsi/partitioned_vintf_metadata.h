// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_analyzer.h"
#include "zerodroid/gsi/vintf_metadata_validator.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

enum class VintfMetadataPartition {
  kSystem,
  kSystemExt,
  kProduct,
  kVendor,
  kOdm,
};

struct PartitionedVintfDocument {
  VintfMetadataPartition partition = VintfMetadataPartition::kSystem;
  VintfDocumentKind kind = VintfDocumentKind::kManifest;
  std::string path;
  std::string contents;
};

struct PartitionedVintfLoadResult {
  bool success = false;
  std::vector<PartitionedVintfDocument> framework_documents;
  std::vector<PartitionedVintfDocument> device_manifests;
  std::vector<std::string> warnings;
  std::vector<std::string> errors;
};

struct PartitionedVintfMetadataLimits {
  std::size_t maximum_document_bytes = 1024U * 1024U;
  std::size_t maximum_documents = 32;
};

class PartitionedVintfMetadata final {
 public:
  explicit PartitionedVintfMetadata(
      PartitionedVintfMetadataLimits limits = {}) : limits_(limits) {}

  [[nodiscard]] PartitionedVintfLoadResult load(
      const GsiMetadataSource& source) const;

 private:
  PartitionedVintfMetadataLimits limits_;
};

}  // namespace zerodroid::gsi
