// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_image_descriptor.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

using zerodroid::gsi::AndroidRelease;
using zerodroid::gsi::ContainerFormat;
using zerodroid::gsi::CpuArchitecture;
using zerodroid::gsi::Distribution;
using zerodroid::gsi::FilesystemFormat;
using zerodroid::gsi::GsiImageDescriptor;
using zerodroid::gsi::GsiImageDescriptorValidator;
using zerodroid::gsi::ReleaseTrack;
using zerodroid::gsi::ValidationCode;
using zerodroid::gsi::ValidationSeverity;

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

GsiImageDescriptor valid_pixelos_android18() {
  GsiImageDescriptor descriptor;
  descriptor.distribution = Distribution::kPixelOs;
  descriptor.container_format = ContainerFormat::kZipArchive;
  descriptor.filesystem_format = FilesystemFormat::kExt4;
  descriptor.architecture = CpuArchitecture::kArm64;
  descriptor.release = AndroidRelease{
      .major = 18,
      .minor = 0,
      .api_level = std::nullopt,
      .codename = "",
      .build_fingerprint = "PixelOS/zerodroid_gsi/arm64",
      .track = ReleaseTrack::kStable,
  };
  descriptor.partition_name = "system";
  descriptor.image_size_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
  descriptor.sha256 = std::string(64, 'a');
  descriptor.is_gsi_artifact = true;
  descriptor.source_is_read_only = true;
  descriptor.source_was_modified = false;
  descriptor.has_build_properties = true;
  descriptor.has_framework_vintf_metadata = true;
  descriptor.contains_vendor_partition = false;
  return descriptor;
}

bool contains_code(const zerodroid::gsi::ValidationReport& report,
                   ValidationCode code,
                   ValidationSeverity severity) {
  for (const auto& issue : report.issues) {
    if (issue.code == code && issue.severity == severity) return true;
  }
  return false;
}

}  // namespace

int main() {
  {
    const auto report =
        GsiImageDescriptorValidator::validate(valid_pixelos_android18());
    require(report.is_valid(),
            "A validated PixelOS Android 18 ARM64 GSI should be accepted.");
    require(!report.has_warnings(),
            "A fully identified stable image should not produce warnings.");
  }

  {
    auto descriptor = valid_pixelos_android18();
    descriptor.architecture = CpuArchitecture::kX86_64;
    const auto report = GsiImageDescriptorValidator::validate(descriptor);
    require(!report.is_valid(),
            "Non-ARM64 images must be rejected by the initial backend.");
    require(contains_code(report, ValidationCode::kUnsupportedArchitecture,
                          ValidationSeverity::kError),
            "The report must identify the unsupported architecture.");
  }

  {
    auto descriptor = valid_pixelos_android18();
    descriptor.is_gsi_artifact = false;
    const auto report = GsiImageDescriptorValidator::validate(descriptor);
    require(contains_code(report, ValidationCode::kNotGsiArtifact,
                          ValidationSeverity::kError),
            "A non-GSI firmware package must not be accepted as a GSI.");
  }

  {
    auto descriptor = valid_pixelos_android18();
    descriptor.sha256 = "not-a-digest";
    const auto report = GsiImageDescriptorValidator::validate(descriptor);
    require(contains_code(report, ValidationCode::kInvalidSha256,
                          ValidationSeverity::kError),
            "Malformed SHA-256 values must be rejected.");
  }

  {
    auto descriptor = valid_pixelos_android18();
    descriptor.source_was_modified = true;
    const auto report = GsiImageDescriptorValidator::validate(descriptor);
    require(contains_code(report, ValidationCode::kModifiedSourceImage,
                          ValidationSeverity::kError),
            "Modified source images must be rejected.");
  }

  {
    auto descriptor = valid_pixelos_android18();
    descriptor.contains_vendor_partition = true;
    const auto report = GsiImageDescriptorValidator::validate(descriptor);
    require(report.is_valid(),
            "A wrapper archive may contain extra partitions if system is extracted independently.");
    require(report.has_warnings(),
            "Unexpected vendor content must be surfaced as a warning.");
  }

  std::cout << "All GSI image descriptor tests passed.\n";
  return EXIT_SUCCESS;
}
