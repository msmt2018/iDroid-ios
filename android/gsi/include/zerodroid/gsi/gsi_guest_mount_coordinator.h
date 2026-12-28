// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_guest_block_device.h"
#include "zerodroid/gsi/gsi_guest_system_image_set.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

enum class GsiGuestMountState {
  kIdle,
  kMounting,
  kMounted,
  kRollingBack,
  kUnmounting,
  kCleanupRequired,
};

class GsiGuestMountHandle {
 public:
  virtual ~GsiGuestMountHandle() = default;
};

class GsiGuestMountBackend {
 public:
  virtual ~GsiGuestMountBackend() = default;

  [[nodiscard]] virtual std::unique_ptr<GsiGuestMountHandle> mount_read_only(
      std::string_view partition_name, std::string_view mount_point,
      const GsiGuestBlockDevice& block_device, std::string& error) = 0;

  [[nodiscard]] virtual bool unmount(
      GsiGuestMountHandle& handle, std::string& error) noexcept = 0;
};

struct GsiGuestMountedPartition final {
  std::string partition_name;
  std::string mount_point;
};

class GsiGuestMountCoordinator final {
 public:
  GsiGuestMountCoordinator(
      std::unique_ptr<GsiGuestSystemImageSet> image_set,
      GsiGuestMountBackend& backend);
  ~GsiGuestMountCoordinator();

  GsiGuestMountCoordinator(const GsiGuestMountCoordinator&) = delete;
  GsiGuestMountCoordinator& operator=(const GsiGuestMountCoordinator&) = delete;

  [[nodiscard]] bool mount(std::string& error);
  [[nodiscard]] bool unmount(std::string& error) noexcept;

  [[nodiscard]] GsiGuestMountState state() const noexcept;
  [[nodiscard]] std::vector<GsiGuestMountedPartition> mounted_partitions() const;
  [[nodiscard]] std::string_view generation_id() const noexcept;

 private:
  struct MountedResource final {
    std::string partition_name;
    std::string mount_point;
    std::unique_ptr<GsiGuestBlockDevice> block_device;
    std::unique_ptr<GsiGuestMountHandle> handle;
  };

  [[nodiscard]] bool rollback(std::string& error) noexcept;
  [[nodiscard]] static std::string mount_point_for(
      std::string_view partition_name);

  std::unique_ptr<GsiGuestSystemImageSet> image_set_;
  GsiGuestMountBackend& backend_;
  std::vector<MountedResource> mounted_;
  GsiGuestMountState state_ = GsiGuestMountState::kIdle;
};

}  // namespace zerodroid::gsi
