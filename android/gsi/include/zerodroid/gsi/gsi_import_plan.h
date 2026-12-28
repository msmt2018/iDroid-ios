// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_descriptor.h"
#include "zerodroid/gsi/gsi_partition_set_validator.h"
#include "zerodroid/gsi/gsi_image_analyzer.h"
#include "zerodroid/gsi/partitioned_gsi_metadata_source.h"
#include "zerodroid/gsi/partitioned_vintf_compatibility.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace zerodroid::gsi {

struct GsiPartitionDigestDescriptor {
  std::string partition_name;
  std::uint64_t image_size_bytes = 0;
  FilesystemFormat filesystem_format = FilesystemFormat::kUnknown;
  std::string sha256;
};

struct GsiImportPlanRequest {
  std::vector<GsiPartitionImage> partitions;
  GsiPartitionSetPolicy partition_policy;
  // Legacy injection point retained for source compatibility. The builder
  // deliberately ignores it and reads metadata from validated image sources.
  GsiPartitionMetadataSources metadata_sources;
  Distribution distribution = Distribution::kUnknown;
  ContainerFormat container_format = ContainerFormat::kUnknown;
  std::string system_sha256;
  std::map<std::string, std::string> partition_sha256;
  bool source_is_read_only = true;
  bool source_was_modified = false;
  bool artifact_claimed_gsi = true;
};

struct GsiImportPlan {
  [[nodiscard]] const GsiImageDescriptor& descriptor() const noexcept {
    return descriptor_;
  }
  [[nodiscard]] const GsiImageAnalysis& image_analysis() const noexcept {
    return image_analysis_;
  }
  [[nodiscard]] const GsiPartitionSetReport& partition_report() const noexcept {
    return partition_report_;
  }
  [[nodiscard]] const PartitionedVintfLoadResult& vintf_metadata() const noexcept {
    return vintf_metadata_;
  }
  [[nodiscard]] const PartitionedVintfCompatibilityReport&
  vintf_compatibility() const noexcept {
    return vintf_compatibility_;
  }
  [[nodiscard]] const std::vector<GsiPartitionDigestDescriptor>&
  partition_digests() const noexcept { return partition_digests_; }
  [[nodiscard]] const std::vector<std::string>& warnings() const noexcept {
    return warnings_;
  }

 private:
  friend class GsiImportPlanBuilder;
  GsiImageDescriptor descriptor_;
  GsiImageAnalysis image_analysis_;
  GsiPartitionSetReport partition_report_;
  PartitionedVintfLoadResult vintf_metadata_;
  PartitionedVintfCompatibilityReport vintf_compatibility_;
  std::vector<GsiPartitionDigestDescriptor> partition_digests_;
  std::vector<std::string> warnings_;
};

struct GsiImportPlanBuildResult {
  bool success = false;
  std::shared_ptr<const GsiImportPlan> plan;
  std::vector<std::string> errors;
};

struct GsiImportPlanLimits {
  GsiImageAnalyzerOptions analyzer;
  PartitionedVintfMetadataLimits vintf_metadata;
  PartitionedVintfCompatibilityLimits vintf_compatibility;
};

class GsiImportPlanBuilder final {
 public:
  explicit GsiImportPlanBuilder(GsiImportPlanLimits limits = {})
      : limits_(limits) {}

  [[nodiscard]] GsiImportPlanBuildResult build(
      const GsiImportPlanRequest& request) const;

 private:
  GsiImportPlanLimits limits_;
};

}  // namespace zerodroid::gsi
