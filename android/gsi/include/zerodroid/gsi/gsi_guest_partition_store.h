// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/guest_filesystem_image_probe.h"
#include "zerodroid/gsi/gsi_partition_set_manifest.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

// A snapshot pins one immutable committed generation. Every partition opened
// from this object belongs to the same CURRENT generation, even if a newer
// generation is published while the guest is starting.
class GsiGuestPartitionSetSnapshot {
 public:
  virtual ~GsiGuestPartitionSetSnapshot() = default;

  [[nodiscard]] virtual std::string_view generation_id() const noexcept = 0;
  [[nodiscard]] virtual const std::vector<std::string>&
  partition_names() const noexcept = 0;
  [[nodiscard]] virtual const std::vector<GsiPartitionManifestEntry>&
  partition_descriptors() const noexcept = 0;
  [[nodiscard]] virtual std::unique_ptr<GuestImageSource> open_partition(
      std::string_view partition_name, std::string& error) const = 0;
};

class GsiGuestPartitionStore {
 public:
  virtual ~GsiGuestPartitionStore() = default;

  [[nodiscard]] virtual std::unique_ptr<GsiGuestPartitionSetSnapshot>
  open_current_set(std::string& error) const = 0;
};

}  // namespace zerodroid::gsi
