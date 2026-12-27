// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

enum class Distribution {
  kGoogle,
  kAosp,
  kPixelOs,
  kAospDerived,
  kUnknown,
};

enum class ContainerFormat {
  kRawImage,
  kAndroidSparseImage,
  kZipArchive,
  kPayloadPartition,
  kUnknown,
};

enum class FilesystemFormat {
  kExt4,
  kErofs,
  kUnknown,
};

enum class CpuArchitecture {
  kArm64,
  kArm32,
  kX86_64,
  kX86,
  kUnknown,
};

enum class ReleaseTrack {
  kStable,
  kBeta,
  kPreview,
  kUnknown,
};

enum class ValidationSeverity {
  kWarning,
  kError,
};

enum class ValidationCode {
  kNotGsiArtifact,
  kUnsupportedAndroidRelease,
  kUnsupportedArchitecture,
  kUnknownContainerFormat,
  kUnsupportedFilesystem,
  kInvalidPartitionName,
  kEmptyImage,
  kInvalidSha256,
  kMissingBuildProperties,
  kMissingFrameworkVintfMetadata,
  kWritableSourceImage,
  kModifiedSourceImage,
  kUnexpectedVendorPartition,
  kUnknownReleaseTrack,
};

struct AndroidRelease {
  std::uint8_t major = 0;
  std::uint8_t minor = 0;
  std::optional<std::uint32_t> api_level;
  std::string codename;
  std::string build_fingerprint;
  ReleaseTrack track = ReleaseTrack::kUnknown;
};

struct GsiImageDescriptor {
  Distribution distribution = Distribution::kUnknown;
  ContainerFormat container_format = ContainerFormat::kUnknown;
  FilesystemFormat filesystem_format = FilesystemFormat::kUnknown;
  CpuArchitecture architecture = CpuArchitecture::kUnknown;
  AndroidRelease release;

  std::string partition_name = "system";
  std::uint64_t image_size_bytes = 0;
  std::string sha256;

  bool is_gsi_artifact = false;
  bool source_is_read_only = true;
  bool source_was_modified = false;
  bool has_build_properties = false;
  bool has_framework_vintf_metadata = false;
  bool contains_vendor_partition = false;
};

struct ValidationIssue {
  ValidationSeverity severity = ValidationSeverity::kError;
  ValidationCode code = ValidationCode::kNotGsiArtifact;
  std::string message;
};

struct ValidationReport {
  std::vector<ValidationIssue> issues;

  [[nodiscard]] bool is_valid() const noexcept;
  [[nodiscard]] bool has_warnings() const noexcept;
};

class GsiImageDescriptorValidator final {
 public:
  [[nodiscard]] static ValidationReport validate(
      const GsiImageDescriptor& descriptor);

 private:
  [[nodiscard]] static bool is_sha256(std::string_view value) noexcept;
  [[nodiscard]] static bool is_system_partition(
      std::string_view partition_name) noexcept;
};

}  // namespace zerodroid::gsi
