// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace zerodroid::gsi {

enum class VintfDocumentKind {
  kManifest,
  kCompatibilityMatrix,
};

struct VintfXmlLimits {
  std::size_t maximum_bytes = 1024U * 1024U;
  std::size_t maximum_elements = 32768;
  std::size_t maximum_depth = 64;
  std::size_t maximum_attributes_per_element = 64;
};

struct VintfXmlValidation {
  bool valid = false;
  std::size_t element_count = 0;
  std::string root_name;
  std::string error;
};

class VintfMetadataValidator final {
 public:
  explicit VintfMetadataValidator(VintfXmlLimits limits = {})
      : limits_(limits) {}

  [[nodiscard]] VintfXmlValidation validate(
      std::string_view document, VintfDocumentKind expected_kind) const;

 private:
  VintfXmlLimits limits_;
};

}  // namespace zerodroid::gsi
