// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_descriptor.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

class GsiMetadataSource {
 public:
  virtual ~GsiMetadataSource() = default;
  [[nodiscard]] virtual std::optional<std::string> read_text_file(
      std::string_view absolute_path, std::size_t maximum_bytes,
      std::string& error) const = 0;
};

enum class ImageEvidenceKind {
  kBuildProperties,
  kAndroidRelease,
  kApiLevel,
  kBuildFingerprint,
  kArm64Abi,
  kTrebleEnabled,
  kFrameworkVintfManifest,
  kFrameworkVintfMatrix,
};

struct ImageEvidence {
  ImageEvidenceKind kind = ImageEvidenceKind::kBuildProperties;
  std::string source_path;
  std::string detail;
};

struct GsiImageAnalysis {
  AndroidRelease release;
  CpuArchitecture architecture = CpuArchitecture::kUnknown;
  bool has_build_properties = false;
  bool has_framework_vintf_metadata = false;
  bool treble_enabled = false;
  bool gsi_compatibility_indicated = false;
  std::string build_fingerprint;
  std::vector<ImageEvidence> evidence;
  std::vector<std::string> warnings;
  std::vector<std::string> errors;

  [[nodiscard]] bool usable_for_descriptor_validation() const noexcept;
};

struct GsiImageAnalyzerOptions {
  std::size_t maximum_build_prop_bytes = 256U * 1024U;
  std::size_t maximum_vintf_file_bytes = 1024U * 1024U;
  std::size_t maximum_property_count = 8192;
};

class GsiImageAnalyzer final {
 public:
  explicit GsiImageAnalyzer(GsiImageAnalyzerOptions options = {})
      : options_(options) {}

  [[nodiscard]] GsiImageAnalysis analyze(
      const GsiMetadataSource& source) const;

 private:
  GsiImageAnalyzerOptions options_;
};

}  // namespace zerodroid::gsi
