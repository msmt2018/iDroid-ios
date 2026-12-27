// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/vintf_compatibility_checker.h"
#include "zerodroid/gsi/vintf_metadata_validator.h"

#include <string>
#include <string_view>

namespace zerodroid::gsi {

struct VintfDeviceManifestParseResult {
  bool valid = false;
  VintfDeviceManifest manifest;
  std::string error;
};

struct VintfFrameworkMatrixParseResult {
  bool valid = false;
  VintfFrameworkMatrix matrix;
  std::string error;
};

struct VintfModelParserLimits {
  VintfXmlLimits xml;
  std::size_t maximum_hals = 4096;
  std::size_t maximum_versions_per_hal = 128;
  std::size_t maximum_interfaces_per_hal = 512;
  std::size_t maximum_instances_per_interface = 512;
  std::size_t maximum_text_bytes = 512;
};

class VintfModelParser final {
 public:
  explicit VintfModelParser(VintfModelParserLimits limits = {})
      : limits_(limits) {}

  [[nodiscard]] VintfDeviceManifestParseResult parse_device_manifest(
      std::string_view xml) const;

  [[nodiscard]] VintfFrameworkMatrixParseResult parse_framework_matrix(
      std::string_view xml) const;

 private:
  VintfModelParserLimits limits_;
};

}  // namespace zerodroid::gsi
