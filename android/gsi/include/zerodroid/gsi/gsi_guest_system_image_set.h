// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_partition_store.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

struct GsiGuestPartitionImage final {
  GsiPartitionManifestEntry descriptor;
  GuestFilesystemInfo filesystem;
  std::unique_ptr<GuestImageSource> image;
};

class GsiGuestSystemImageSet final {
 public:
  GsiGuestSystemImageSet(const GsiGuestSystemImageSet&) = delete;
  GsiGuestSystemImageSet& operator=(const GsiGuestSystemImageSet&) = delete;
  GsiGuestSystemImageSet(GsiGuestSystemImageSet&&) noexcept = default;
  GsiGuestSystemImageSet& operator=(GsiGuestSystemImageSet&&) noexcept = default;

  [[nodiscard]] static std::unique_ptr<GsiGuestSystemImageSet> open(
      const GsiGuestPartitionStore& store, std::string& error,
      GuestFilesystemProbeLimits probe_limits = {});

  [[nodiscard]] std::string_view generation_id() const noexcept;
  [[nodiscard]] const std::vector<GsiGuestPartitionImage>& partitions() const noexcept;
  [[nodiscard]] const GsiGuestPartitionImage* find_partition(
      std::string_view name) const noexcept;

 private:
  explicit GsiGuestSystemImageSet(
      std::unique_ptr<GsiGuestPartitionSetSnapshot> snapshot)
      : snapshot_(std::move(snapshot)) {}

  std::unique_ptr<GsiGuestPartitionSetSnapshot> snapshot_;
  std::vector<GsiGuestPartitionImage> partitions_;
};

}  // namespace zerodroid::gsi
