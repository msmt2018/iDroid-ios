// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_image_descriptor.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

void add_issue(ValidationReport& report, ValidationSeverity severity,
               ValidationCode code, std::string message) {
  report.issues.push_back(
      ValidationIssue{severity, code, std::move(message)});
}

bool is_hex_digit(char value) noexcept {
  return (value >= '0' && value <= '9') ||
         (value >= 'a' && value <= 'f') ||
         (value >= 'A' && value <= 'F');
}

}  // namespace

bool ValidationReport::is_valid() const noexcept {
  return std::none_of(issues.begin(), issues.end(), [](const auto& issue) {
    return issue.severity == ValidationSeverity::kError;
  });
}

bool ValidationReport::has_warnings() const noexcept {
  return std::any_of(issues.begin(), issues.end(), [](const auto& issue) {
    return issue.severity == ValidationSeverity::kWarning;
  });
}

bool GsiImageDescriptorValidator::is_sha256(
    std::string_view value) noexcept {
  return value.size() == 64 &&
         std::all_of(value.begin(), value.end(), is_hex_digit);
}

bool GsiImageDescriptorValidator::is_system_partition(
    std::string_view partition_name) noexcept {
  return partition_name == "system" || partition_name == "system_a" ||
         partition_name == "system_b";
}

ValidationReport GsiImageDescriptorValidator::validate(
    const GsiImageDescriptor& descriptor) {
  ValidationReport report;

  if (!descriptor.is_gsi_artifact) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kNotGsiArtifact,
              "The selected artifact is not identified as a GSI system image.");
  }

  if (descriptor.release.major < 8 || descriptor.release.major > 18) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kUnsupportedAndroidRelease,
              "The Android release is outside the configured Android 8-18 target range.");
  }

  if (descriptor.architecture != CpuArchitecture::kArm64) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kUnsupportedArchitecture,
              "The initial userspace engine accepts ARM64 GSI images only.");
  }

  if (descriptor.container_format == ContainerFormat::kUnknown) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kUnknownContainerFormat,
              "The image container format has not been identified.");
  }

  if (descriptor.filesystem_format != FilesystemFormat::kExt4 &&
      descriptor.filesystem_format != FilesystemFormat::kErofs) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kUnsupportedFilesystem,
              "The system image filesystem must be a supported ext4 or EROFS image.");
  }

  if (!is_system_partition(descriptor.partition_name)) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kInvalidPartitionName,
              "A GSI artifact must resolve to the system partition.");
  }

  if (descriptor.image_size_bytes == 0) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kEmptyImage,
              "The system image is empty.");
  }

  if (!is_sha256(descriptor.sha256)) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kInvalidSha256,
              "A verified 64-character SHA-256 digest is required.");
  }

  if (!descriptor.has_build_properties) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kMissingBuildProperties,
              "The image does not expose readable Android build properties.");
  }

  if (descriptor.release.major >= 9 &&
      !descriptor.has_framework_vintf_metadata) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kMissingFrameworkVintfMetadata,
              "Android 9 and later profiles require framework VINTF metadata.");
  }

  if (!descriptor.source_is_read_only) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kWritableSourceImage,
              "Imported source images must remain immutable; use a writable overlay.");
  }

  if (descriptor.source_was_modified) {
    add_issue(report, ValidationSeverity::kError,
              ValidationCode::kModifiedSourceImage,
              "The source image was modified before validation.");
  }

  if (descriptor.contains_vendor_partition) {
    add_issue(report, ValidationSeverity::kWarning,
              ValidationCode::kUnexpectedVendorPartition,
              "The artifact also contains vendor data; only the validated system partition may be imported.");
  }

  if (descriptor.release.track == ReleaseTrack::kUnknown) {
    add_issue(report, ValidationSeverity::kWarning,
              ValidationCode::kUnknownReleaseTrack,
              "Preview, Beta or Stable status is unknown and must be resolved from release metadata.");
  }

  return report;
}

}  // namespace zerodroid::gsi
