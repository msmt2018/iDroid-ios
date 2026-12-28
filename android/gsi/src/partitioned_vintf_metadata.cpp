// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/partitioned_vintf_metadata.h"

#include <array>
#include <string>
#include <utility>

namespace zerodroid::gsi {
namespace {

struct Candidate {
  VintfMetadataPartition partition;
  VintfDocumentKind kind;
  std::string_view path;
  bool framework;
};

constexpr std::array<Candidate, 10> kCandidates{{
    {VintfMetadataPartition::kSystem, VintfDocumentKind::kManifest,
     "/system/etc/vintf/manifest.xml", true},
    {VintfMetadataPartition::kSystem, VintfDocumentKind::kCompatibilityMatrix,
     "/system/etc/vintf/compatibility_matrix.xml", true},
    {VintfMetadataPartition::kSystemExt, VintfDocumentKind::kManifest,
     "/system_ext/etc/vintf/manifest.xml", true},
    {VintfMetadataPartition::kSystemExt,
     VintfDocumentKind::kCompatibilityMatrix,
     "/system_ext/etc/vintf/compatibility_matrix.xml", true},
    {VintfMetadataPartition::kProduct, VintfDocumentKind::kManifest,
     "/product/etc/vintf/manifest.xml", true},
    {VintfMetadataPartition::kProduct,
     VintfDocumentKind::kCompatibilityMatrix,
     "/product/etc/vintf/compatibility_matrix.xml", true},
    {VintfMetadataPartition::kVendor, VintfDocumentKind::kManifest,
     "/vendor/etc/vintf/manifest.xml", false},
    {VintfMetadataPartition::kOdm, VintfDocumentKind::kManifest,
     "/odm/etc/vintf/manifest.xml", false},
    {VintfMetadataPartition::kVendor,
     VintfDocumentKind::kCompatibilityMatrix,
     "/vendor/etc/vintf/compatibility_matrix.xml", false},
    {VintfMetadataPartition::kOdm,
     VintfDocumentKind::kCompatibilityMatrix,
     "/odm/etc/vintf/compatibility_matrix.xml", false},
}};

}  // namespace

PartitionedVintfLoadResult PartitionedVintfMetadata::load(
    const GsiMetadataSource& source) const {
  PartitionedVintfLoadResult result;
  if (limits_.maximum_document_bytes == 0 ||
      limits_.maximum_documents == 0) {
    result.errors.emplace_back("Partitioned VINTF limits must be non-zero");
    return result;
  }

  VintfMetadataValidator validator(
      VintfXmlLimits{limits_.maximum_document_bytes});
  std::size_t loaded = 0;
  for (const Candidate& candidate : kCandidates) {
    std::string read_error;
    auto contents = source.read_text_file(
        candidate.path, limits_.maximum_document_bytes, read_error);
    if (!contents.has_value()) {
      if (!read_error.empty() && read_error != "not found" &&
          read_error.find("unavailable") == std::string::npos) {
        result.warnings.emplace_back(std::string(candidate.path) + ": " +
                                     read_error);
      }
      continue;
    }
    if (contents->size() > limits_.maximum_document_bytes) {
      result.errors.emplace_back(std::string(candidate.path) +
                                 " exceeds configured byte limit");
      continue;
    }
    if (loaded >= limits_.maximum_documents) {
      result.errors.emplace_back("Partitioned VINTF document-count limit exceeded");
      break;
    }

    const auto validation = validator.validate(*contents, candidate.kind);
    if (!validation.valid) {
      result.errors.emplace_back(std::string(candidate.path) + ": " +
                                 validation.error);
      continue;
    }

    PartitionedVintfDocument document{
        candidate.partition, candidate.kind, std::string(candidate.path),
        std::move(*contents)};
    if (candidate.framework) {
      result.framework_documents.push_back(std::move(document));
    } else if (candidate.kind == VintfDocumentKind::kManifest) {
      result.device_manifests.push_back(std::move(document));
    } else {
      result.warnings.emplace_back(
          std::string(candidate.path) +
          ": device compatibility matrix retained as non-framework evidence");
    }
    ++loaded;
  }

  if (result.framework_documents.empty()) {
    result.errors.emplace_back(
        "No valid framework VINTF document found in system/system_ext/product");
  }
  if (result.device_manifests.empty()) {
    result.warnings.emplace_back(
        "No vendor or odm device manifest was found; device HAL compatibility is unverified");
  }
  result.success = result.errors.empty();
  return result;
}

}  // namespace zerodroid::gsi
