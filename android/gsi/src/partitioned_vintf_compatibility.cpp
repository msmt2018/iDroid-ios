// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/partitioned_vintf_compatibility.h"

#include <algorithm>
#include <set>
#include <string>
#include <utility>

namespace zerodroid::gsi {
namespace {

bool merge_device_hal(VintfDeviceManifest& target,
                      const VintfHalDeclaration& incoming,
                      std::string& error) {
  auto found = std::find_if(
      target.hals.begin(), target.hals.end(),
      [&incoming](const VintfHalDeclaration& item) {
        return item.name == incoming.name;
      });
  if (found == target.hals.end()) {
    target.hals.push_back(incoming);
    return true;
  }
  if (found->format != incoming.format) {
    error = "Conflicting HAL formats across vendor/odm: " + incoming.name;
    return false;
  }

  for (const auto& version : incoming.versions) {
    if (std::find(found->versions.begin(), found->versions.end(), version) ==
        found->versions.end()) {
      found->versions.push_back(version);
    }
  }
  for (const auto& incoming_interface : incoming.interfaces) {
    auto interface = std::find_if(
        found->interfaces.begin(), found->interfaces.end(),
        [&incoming_interface](const VintfInterfaceInstance& item) {
          return item.name == incoming_interface.name;
        });
    if (interface == found->interfaces.end()) {
      found->interfaces.push_back(incoming_interface);
      continue;
    }
    for (const auto& instance : incoming_interface.instances) {
      if (std::find(interface->instances.begin(), interface->instances.end(),
                    instance) == interface->instances.end()) {
        interface->instances.push_back(instance);
      }
    }
  }
  return true;
}

}  // namespace

PartitionedVintfCompatibilityReport PartitionedVintfCompatibility::evaluate(
    const PartitionedVintfLoadResult& metadata) const {
  PartitionedVintfCompatibilityReport result;
  result.warnings = metadata.warnings;
  if (!metadata.success) {
    result.errors = metadata.errors;
    if (result.errors.empty()) {
      result.errors.emplace_back("Partitioned VINTF metadata was not loaded successfully");
    }
    return result;
  }
  if (limits_.maximum_aggregate_hals == 0) {
    result.errors.emplace_back("Aggregate HAL limit must be non-zero");
    return result;
  }

  VintfModelParser parser(limits_.parser);
  for (const auto& document : metadata.device_manifests) {
    if (document.kind != VintfDocumentKind::kManifest) {
      result.errors.emplace_back(
          document.path + ": device compatibility input must be a manifest");
      continue;
    }
    const auto parsed = parser.parse_device_manifest(document.contents);
    if (!parsed.valid) {
      result.errors.emplace_back(document.path + ": " + parsed.error);
      continue;
    }
    for (const auto& hal : parsed.manifest.hals) {
      if (result.combined_device_manifest.hals.size() >=
          limits_.maximum_aggregate_hals) {
        result.errors.emplace_back("Combined device HAL count exceeds configured limit");
        break;
      }
      std::string merge_error;
      if (!merge_device_hal(result.combined_device_manifest, hal, merge_error)) {
        result.errors.push_back(document.path + ": " + merge_error);
      }
    }
  }

  VintfCompatibilityChecker checker(limits_.checker);
  for (const auto& document : metadata.framework_documents) {
    if (document.kind != VintfDocumentKind::kCompatibilityMatrix) {
      result.warnings.emplace_back(
          document.path +
          ": framework manifest is retained as metadata but is not a compatibility matrix");
      continue;
    }
    const auto parsed = parser.parse_framework_matrix(document.contents);
    if (!parsed.valid) {
      result.errors.emplace_back(document.path + ": " + parsed.error);
      continue;
    }
    result.matrix_reports.push_back(
        PartitionedVintfMatrixReport{
            document.path,
            checker.check(result.combined_device_manifest, parsed.matrix)});
  }

  if (result.matrix_reports.empty()) {
    result.errors.emplace_back("No parseable framework compatibility matrix found");
  }
  result.evaluated = result.errors.empty();
  result.compatible =
      result.evaluated &&
      std::all_of(result.matrix_reports.begin(), result.matrix_reports.end(),
                  [](const PartitionedVintfMatrixReport& item) {
                    return item.compatibility.compatible;
                  });
  return result;
}

}  // namespace zerodroid::gsi
