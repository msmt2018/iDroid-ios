// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/partitioned_vintf_metadata.h"
#include "zerodroid/gsi/vintf_compatibility_checker.h"
#include "zerodroid/gsi/vintf_model_parser.h"

#include <cstddef>
#include <string>
#include <vector>

namespace zerodroid::gsi {

struct PartitionedVintfCompatibilityLimits {
  VintfModelParserLimits parser;
  VintfCompatibilityLimits checker;
  std::size_t maximum_aggregate_hals = 4096;
};

struct PartitionedVintfMatrixReport {
  std::string source_path;
  VintfCompatibilityReport compatibility;
};

struct PartitionedVintfCompatibilityReport {
  bool evaluated = false;
  bool compatible = false;
  VintfDeviceManifest combined_device_manifest;
  std::vector<PartitionedVintfMatrixReport> matrix_reports;
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
};

class PartitionedVintfCompatibility final {
 public:
  explicit PartitionedVintfCompatibility(
      PartitionedVintfCompatibilityLimits limits = {}) : limits_(limits) {}

  [[nodiscard]] PartitionedVintfCompatibilityReport evaluate(
      const PartitionedVintfLoadResult& metadata) const;

 private:
  PartitionedVintfCompatibilityLimits limits_;
};

}  // namespace zerodroid::gsi
