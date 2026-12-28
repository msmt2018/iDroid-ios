// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_system_image_set.h"

#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

std::string calculate_sha256(const GuestImageSource& source,
                             std::string& error) {
  Sha256 digest;
  std::array<std::uint8_t, 64U * 1024U> buffer{};
  std::uint64_t offset = 0;
  while (offset < source.size()) {
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
        buffer.size(), source.size() - offset));
    if (!source.read_at(offset, buffer.data(), count, error)) return {};
    digest.update(std::span<const std::uint8_t>(buffer.data(), count));
    offset += count;
  }
  error.clear();
  return digest.finish();
}

GuestFilesystemType to_filesystem_type(FilesystemFormat format) noexcept {
  switch (format) {
    case FilesystemFormat::kExt4: return GuestFilesystemType::kExt4;
    case FilesystemFormat::kErofs: return GuestFilesystemType::kErofs;
    case FilesystemFormat::kUnknown: return GuestFilesystemType::kUnknown;
  }
  return GuestFilesystemType::kUnknown;
}

}  // namespace

std::unique_ptr<GsiGuestSystemImageSet> GsiGuestSystemImageSet::open(
    const GsiGuestPartitionStore& store, std::string& error,
    GuestFilesystemProbeLimits probe_limits) {
  auto snapshot = store.open_current_set(error);
  if (!snapshot) return nullptr;
  auto result = std::unique_ptr<GsiGuestSystemImageSet>(
      new GsiGuestSystemImageSet(std::move(snapshot)));
  const auto& descriptors = result->snapshot_->partition_descriptors();
  if (descriptors.empty() || descriptors.size() !=
                                 result->snapshot_->partition_names().size()) {
    error = "Pinned guest snapshot has no complete partition manifest";
    return nullptr;
  }

  GuestFilesystemImageProbe probe(probe_limits);
  result->partitions_.reserve(descriptors.size());
  for (const auto& descriptor : descriptors) {
    auto image = result->snapshot_->open_partition(descriptor.partition_name, error);
    if (!image) return nullptr;
    if (image->size() != descriptor.image_size_bytes) {
      error = descriptor.partition_name + ": image size changed after snapshot validation";
      return nullptr;
    }
    const std::string digest = calculate_sha256(*image, error);
    if (!error.empty()) return nullptr;
    if (digest != descriptor.sha256) {
      error = descriptor.partition_name + ": SHA-256 verification failed before guest startup";
      return nullptr;
    }
    auto filesystem = probe.inspect(*image);
    if (!filesystem.valid ||
        filesystem.type != to_filesystem_type(descriptor.filesystem_format)) {
      error = descriptor.partition_name +
              ": filesystem probe does not match the committed manifest";
      if (!filesystem.error.empty()) error += ": " + filesystem.error;
      return nullptr;
    }
    result->partitions_.push_back(
        {descriptor, std::move(filesystem), std::move(image)});
  }
  if (result->find_partition("system") == nullptr) {
    error = "Pinned guest image set is missing the system partition";
    return nullptr;
  }
  error.clear();
  return result;
}

std::string_view GsiGuestSystemImageSet::generation_id() const noexcept {
  return snapshot_->generation_id();
}

const std::vector<GsiGuestPartitionImage>&
GsiGuestSystemImageSet::partitions() const noexcept {
  return partitions_;
}

const GsiGuestPartitionImage* GsiGuestSystemImageSet::find_partition(
    std::string_view name) const noexcept {
  const auto found = std::find_if(
      partitions_.begin(), partitions_.end(),
      [name](const GsiGuestPartitionImage& partition) {
        return partition.descriptor.partition_name == name;
      });
  return found == partitions_.end() ? nullptr : &*found;
}

}  // namespace zerodroid::gsi
