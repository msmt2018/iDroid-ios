// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_set_validator.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace zerodroid::gsi {
namespace {

struct PartitionName {
  GsiPartitionRole role;
  const char* canonical;
};

constexpr std::array<PartitionName, 5> kPartitions{{
    {GsiPartitionRole::kSystem, "system"},
    {GsiPartitionRole::kVendor, "vendor"},
    {GsiPartitionRole::kSystemExt, "system_ext"},
    {GsiPartitionRole::kProduct, "product"},
    {GsiPartitionRole::kOdm, "odm"},
}};

void add_issue(GsiPartitionSetReport& report, std::string name,
               std::string message) {
  report.issues.push_back(
      GsiPartitionValidationIssue{true, std::move(name), std::move(message)});
}

bool resolve_name(std::string_view input, bool allow_slot_suffix,
                  PartitionName& output) {
  std::string_view name = input;
  if (allow_slot_suffix && name.size() > 2 &&
      (name.substr(name.size() - 2) == "_a" ||
       name.substr(name.size() - 2) == "_b")) {
    name.remove_suffix(2);
  }
  for (const auto& candidate : kPartitions) {
    if (name == candidate.canonical) {
      output = candidate;
      return true;
    }
  }
  return false;
}

}  // namespace

GsiPartitionSetReport GsiPartitionSetValidator::validate(
    const std::vector<GsiPartitionImage>& images) const {
  GsiPartitionSetReport report;
  if (policy_.maximum_partitions == 0 ||
      policy_.maximum_partitions > kPartitions.size()) {
    add_issue(report, {}, "Partition-set maximum is outside the supported range");
    return report;
  }
  if (images.empty()) {
    add_issue(report, {}, "No guest partition images were supplied");
    return report;
  }
  if (images.size() > policy_.maximum_partitions) {
    add_issue(report, {}, "Partition count exceeds the configured maximum");
    return report;
  }

  std::array<bool, kPartitions.size()> present{};
  for (const auto& image : images) {
    PartitionName resolved{};
    if (!resolve_name(image.partition_name, policy_.allow_slot_suffix,
                      resolved)) {
      add_issue(report, image.partition_name,
                "Unknown guest partition name; accepted roles are system, vendor, system_ext, product and odm");
      continue;
    }
    const auto index = static_cast<std::size_t>(resolved.role);
    if (present[index]) {
      add_issue(report, image.partition_name,
                "Duplicate partition role; slot variants cannot be supplied together");
      continue;
    }
    present[index] = true;
    if (image.source == nullptr) {
      add_issue(report, image.partition_name, "Partition image source is null");
      continue;
    }

    const auto filesystem = probe_.inspect(*image.source);
    if (!filesystem.valid) {
      add_issue(report, image.partition_name,
                filesystem.error.empty() ? "Partition filesystem probe failed"
                                         : filesystem.error);
      continue;
    }
    if (image.expected_filesystem != GuestFilesystemType::kUnknown &&
        image.expected_filesystem != filesystem.type) {
      add_issue(report, image.partition_name,
                "Probed filesystem type does not match the declared partition format");
      continue;
    }
    report.partitions.push_back(
        GsiValidatedPartition{resolved.role, resolved.canonical, filesystem});
  }

  for (const auto& required : policy_.required_partitions) {
    PartitionName resolved{};
    if (!resolve_name(required, policy_.allow_slot_suffix, resolved)) {
      add_issue(report, required,
                "Policy contains an unsupported required partition name");
      continue;
    }
    if (!present[static_cast<std::size_t>(resolved.role)]) {
      add_issue(report, required, "Required guest partition is missing");
    }
  }

  report.valid = report.issues.empty() &&
                 report.partitions.size() == images.size();
  return report;
}

}  // namespace zerodroid::gsi
