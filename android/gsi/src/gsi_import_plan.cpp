// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_import_plan.h"

#include "zerodroid/gsi/erofs_reader.h"
#include "zerodroid/gsi/ext4_reader.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

const GsiValidatedPartition* find_system_partition(
    const GsiPartitionSetReport& report) {
  const auto found = std::find_if(
      report.partitions.begin(), report.partitions.end(),
      [](const GsiValidatedPartition& partition) {
        return partition.role == GsiPartitionRole::kSystem;
      });
  return found == report.partitions.end() ? nullptr : &*found;
}

FilesystemFormat to_descriptor_format(GuestFilesystemType type) {
  switch (type) {
    case GuestFilesystemType::kExt4: return FilesystemFormat::kExt4;
    case GuestFilesystemType::kErofs: return FilesystemFormat::kErofs;
    case GuestFilesystemType::kUnknown: return FilesystemFormat::kUnknown;
  }
  return FilesystemFormat::kUnknown;
}

void append_errors(std::vector<std::string>& target,
                   const std::vector<std::string>& source) {
  target.insert(target.end(), source.begin(), source.end());
}

const GsiPartitionImage* find_partition_input(
    const GsiImportPlanRequest& request,
    const GsiValidatedPartition& partition) {
  const auto found = std::find_if(
      request.partitions.begin(), request.partitions.end(),
      [&partition](const GsiPartitionImage& input) {
        std::string_view name(input.partition_name);
        if (name.size() > 2 &&
            (name.substr(name.size() - 2) == "_a" ||
             name.substr(name.size() - 2) == "_b")) {
          name.remove_suffix(2);
        }
        return name == partition.canonical_name;
      });
  return found == request.partitions.end() ? nullptr : &*found;
}

struct BoundPartitionMetadata {
  std::vector<std::unique_ptr<Ext4Reader>> ext4_readers;
  std::vector<std::unique_ptr<ErofsReader>> erofs_readers;
  std::vector<std::unique_ptr<GsiMetadataSource>> metadata_adapters;
  GsiPartitionMetadataSources sources;
};

bool bind_partition_metadata(const GsiImportPlanRequest& request,
                              const GsiPartitionSetReport& report,
                              BoundPartitionMetadata& binding,
                              std::vector<std::string>& errors) {
  for (const auto& partition : report.partitions) {
    const auto* input = find_partition_input(request, partition);
    if (input == nullptr || input->source == nullptr) {
      errors.push_back(partition.canonical_name +
                       ": validated partition input could not be rebound");
      return false;
    }

    GsiMetadataSource* metadata = nullptr;
    if (partition.filesystem.type == GuestFilesystemType::kExt4) {
      auto reader = std::make_unique<Ext4Reader>(*input->source);
      const auto opened = reader->open();
      if (!opened.valid) {
        errors.push_back(partition.canonical_name +
                         ": ext4 metadata reader rejected the image: " +
                         opened.error);
        return false;
      }
      auto adapter = std::make_unique<Ext4MetadataSource>(*reader);
      metadata = adapter.get();
      binding.ext4_readers.push_back(std::move(reader));
      binding.metadata_adapters.push_back(std::move(adapter));
    } else if (partition.filesystem.type == GuestFilesystemType::kErofs) {
      auto reader = std::make_unique<ErofsReader>(*input->source);
      const auto opened = reader->open();
      if (!opened.valid) {
        errors.push_back(partition.canonical_name +
                         ": EROFS metadata reader rejected the image: " +
                         opened.error);
        return false;
      }
      auto adapter = std::make_unique<ErofsMetadataSource>(*reader);
      metadata = adapter.get();
      binding.erofs_readers.push_back(std::move(reader));
      binding.metadata_adapters.push_back(std::move(adapter));
    } else {
      errors.push_back(partition.canonical_name +
                       ": unsupported filesystem for metadata binding");
      return false;
    }

    switch (partition.role) {
      case GsiPartitionRole::kSystem:
        binding.sources.system = metadata;
        break;
      case GsiPartitionRole::kSystemExt:
        binding.sources.system_ext = metadata;
        break;
      case GsiPartitionRole::kProduct:
        binding.sources.product = metadata;
        break;
      case GsiPartitionRole::kVendor:
        binding.sources.vendor = metadata;
        break;
      case GsiPartitionRole::kOdm:
        binding.sources.odm = metadata;
        break;
    }
  }
  return true;
}

}  // namespace

GsiImportPlanBuildResult GsiImportPlanBuilder::build(
    const GsiImportPlanRequest& request) const {
  GsiImportPlanBuildResult result;
  auto plan = std::make_shared<GsiImportPlan>();

  GsiPartitionSetValidator partition_validator(request.partition_policy);
  plan->partition_report_ = partition_validator.validate(request.partitions);
  for (const auto& issue : plan->partition_report_.issues) {
    result.errors.push_back(
        (issue.partition_name.empty() ? std::string("partition set")
                                      : issue.partition_name) +
        ": " + issue.message);
  }
  if (!plan->partition_report_.valid) return result;

  const auto* system = find_system_partition(plan->partition_report_);
  if (system == nullptr) {
    result.errors.emplace_back("Validated partition set does not contain system");
    return result;
  }


  for (const auto& partition : plan->partition_report_.partitions) {
    std::string digest;
    if (partition.role == GsiPartitionRole::kSystem) {
      digest = request.system_sha256;
    } else {
      const auto found = request.partition_sha256.find(partition.canonical_name);
      if (found != request.partition_sha256.end()) digest = found->second;
    }
    if (digest.size() != 64 ||
        !std::all_of(digest.begin(), digest.end(), [](unsigned char value) {
          return std::isxdigit(value) != 0;
        })) {
      result.errors.push_back(partition.canonical_name +
                              ": a valid SHA-256 digest is required");
      continue;
    }
    plan->partition_digests_.push_back({
        partition.canonical_name,
        partition.filesystem.filesystem_bytes,
        to_descriptor_format(partition.filesystem.type),
        std::move(digest)});
  }
  if (!result.errors.empty()) return result;

  // Metadata is read from the exact image sources that passed partition
  // validation. The legacy request.metadata_sources field is intentionally
  // ignored so callers cannot analyze unrelated or attacker-supplied files.
  BoundPartitionMetadata metadata_binding;
  if (!bind_partition_metadata(request, plan->partition_report_,
                               metadata_binding, result.errors)) {
    return result;
  }
  PartitionedGsiMetadataSource metadata_source(metadata_binding.sources);
  GsiImageAnalyzer analyzer(limits_.analyzer);
  plan->image_analysis_ = analyzer.analyze(metadata_source);
  append_errors(result.errors, plan->image_analysis_.errors);
  if (!plan->image_analysis_.usable_for_descriptor_validation()) {
    if (result.errors.empty()) {
      result.errors.emplace_back(
          "System image metadata is insufficient for descriptor validation");
    }
    return result;
  }

  GsiImageDescriptor descriptor;
  descriptor.distribution = request.distribution;
  descriptor.container_format = request.container_format;
  descriptor.filesystem_format =
      to_descriptor_format(system->filesystem.type);
  descriptor.architecture = plan->image_analysis_.architecture;
  descriptor.release = plan->image_analysis_.release;
  descriptor.partition_name = system->canonical_name;
  descriptor.image_size_bytes = system->filesystem.filesystem_bytes;
  descriptor.sha256 = request.system_sha256;
  descriptor.is_gsi_artifact = request.artifact_claimed_gsi;
  descriptor.source_is_read_only = request.source_is_read_only;
  descriptor.source_was_modified = request.source_was_modified;
  descriptor.has_build_properties = plan->image_analysis_.has_build_properties;
  descriptor.has_framework_vintf_metadata =
      plan->image_analysis_.has_framework_vintf_metadata;
  descriptor.contains_vendor_partition = std::any_of(
      plan->partition_report_.partitions.begin(),
      plan->partition_report_.partitions.end(),
      [](const GsiValidatedPartition& partition) {
        return partition.role == GsiPartitionRole::kVendor;
      });
  const auto descriptor_validation =
      GsiImageDescriptorValidator::validate(descriptor);
  for (const auto& issue : descriptor_validation.issues) {
    if (issue.severity == ValidationSeverity::kError) {
      result.errors.push_back(issue.message);
    } else {
      plan->warnings_.push_back(issue.message);
    }
  }
  if (!descriptor_validation.is_valid()) return result;
  plan->descriptor_ = std::move(descriptor);

  if (plan->image_analysis_.release.major >= 9) {
    PartitionedVintfMetadata vintf_loader(limits_.vintf_metadata);
    plan->vintf_metadata_ = vintf_loader.load(metadata_source);
    append_errors(result.errors, plan->vintf_metadata_.errors);
    plan->warnings_.insert(plan->warnings_.end(),
                           plan->vintf_metadata_.warnings.begin(),
                           plan->vintf_metadata_.warnings.end());
    if (!plan->vintf_metadata_.success) return result;

    PartitionedVintfCompatibility compatibility(limits_.vintf_compatibility);
    plan->vintf_compatibility_ =
        compatibility.evaluate(plan->vintf_metadata_);
    append_errors(result.errors, plan->vintf_compatibility_.errors);
    plan->warnings_.insert(
        plan->warnings_.end(),
        plan->vintf_compatibility_.warnings.begin(),
        plan->vintf_compatibility_.warnings.end());
    if (!plan->vintf_compatibility_.evaluated ||
        !plan->vintf_compatibility_.compatible) {
      for (const auto& matrix : plan->vintf_compatibility_.matrix_reports) {
        for (const auto& issue : matrix.compatibility.issues) {
          if (issue.blocking) {
            result.errors.push_back(matrix.source_path + ": " +
                                    issue.hal_name + ": " + issue.detail);
          }
        }
      }
      if (result.errors.empty()) {
        result.errors.emplace_back(
            "Framework VINTF compatibility could not be established");
      }
      return result;
    }
  } else {
    plan->warnings_.emplace_back(
        "Android 8 profile has no mandatory VINTF compatibility evaluation");
  }

  result.success = true;
  result.plan = std::move(plan);
  return result;
}

}  // namespace zerodroid::gsi
