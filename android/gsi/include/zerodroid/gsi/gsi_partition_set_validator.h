// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zerodroid::gsi {

enum class GsiPartitionRole {
  kSystem,
  kVendor,
  kSystemExt,
  kProduct,
  kOdm,
};

struct GsiPartitionImage {
  std::string partition_name;
  const GuestImageSource* source = nullptr;
  GuestFilesystemType expected_filesystem = GuestFilesystemType::kUnknown;
};

struct GsiPartitionSetPolicy {
  std::vector<std::string> required_partitions{"system"};
  std::size_t maximum_partitions = 5;
  bool allow_slot_suffix = true;
};

struct GsiPartitionValidationIssue {
  bool error = true;
  std::string partition_name;
  std::string message;
};

struct GsiValidatedPartition {
  GsiPartitionRole role = GsiPartitionRole::kSystem;
  std::string canonical_name;
  GuestFilesystemInfo filesystem;
};

struct GsiPartitionSetReport {
  bool valid = false;
  std::vector<GsiValidatedPartition> partitions;
  std::vector<GsiPartitionValidationIssue> issues;
};

class GsiPartitionSetValidator final {
 public:
  explicit GsiPartitionSetValidator(
      GsiPartitionSetPolicy policy = {},
      GuestFilesystemImageProbe probe = GuestFilesystemImageProbe(GuestFilesystemProbeLimits{}))
      : policy_(std::move(policy)), probe_(std::move(probe)) {}

  [[nodiscard]] GsiPartitionSetReport validate(
      const std::vector<GsiPartitionImage>& images) const;

 private:
  GsiPartitionSetPolicy policy_;
  GuestFilesystemImageProbe probe_;
};

}  // namespace zerodroid::gsi
