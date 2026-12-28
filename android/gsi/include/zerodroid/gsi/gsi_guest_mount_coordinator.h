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

struct GsiGuestMountedPartition final {
  std::string partition_name;
  std::string mount_point;
};

struct GsiGuestMountResource final {
  std::string partition_name;
  std::string mount_point;
  std::unique_ptr<GsiGuestBlockDevice> block_device;
  std::unique_ptr<GsiGuestMountHandle> handle;
};

class GsiGuestMountResourceSet final {
 public:
  explicit GsiGuestMountResourceSet(
      std::shared_ptr<GsiGuestSystemImageSet> image_set);

  GsiGuestMountResourceSet(const GsiGuestMountResourceSet&) = delete;
  GsiGuestMountResourceSet& operator=(const GsiGuestMountResourceSet&) = delete;

  [[nodiscard]] std::string_view generation_id() const noexcept;
  [[nodiscard]] std::size_t size() const noexcept;
  [[nodiscard]] const GsiGuestMountResource& at(std::size_t index) const;
  [[nodiscard]] GsiGuestMountResource& at(std::size_t index);
  void pop_back() noexcept;
  [[nodiscard]] bool empty() const noexcept;

 private:
  friend class GsiGuestMountCoordinator;
  std::shared_ptr<GsiGuestSystemImageSet> image_set_;
  std::vector<GsiGuestMountResource> mounted_;
};

class GsiGuestMountBackend {
 public:
  virtual ~GsiGuestMountBackend() = default;

  // A failed return or exception must leave the backend unmounted for this
  // partition. A successful return transfers the live mount handle to caller.
  [[nodiscard]] virtual std::unique_ptr<GsiGuestMountHandle> mount_read_only(
      std::string_view partition_name, std::string_view mount_point,
      const GsiGuestBlockDevice& block_device, std::string& error) = 0;

  [[nodiscard]] virtual bool unmount(
      GsiGuestMountHandle& handle, std::string& error) noexcept = 0;

  // Must retain the resource set until every failed mount has been unmounted.
  // This function must not throw and must keep the image set and block devices alive.
  virtual void retain_failed_mounts(
      std::shared_ptr<GsiGuestMountResourceSet> resources) noexcept = 0;

  // Retries all retained mount cleanup. Successfully unmounted resources must
  // be erased from their resource sets; failed resources remain retained.
  [[nodiscard]] virtual bool retry_orphaned_mounts(
      std::string& error) noexcept = 0;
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
  [[nodiscard]] bool rollback(std::string& error) noexcept;
  [[nodiscard]] static std::string mount_point_for(
      std::string_view partition_name);
  void transfer_failed_resources_to_backend() noexcept;

  std::shared_ptr<GsiGuestMountResourceSet> resources_;
  GsiGuestMountBackend& backend_;
  GsiGuestMountState state_ = GsiGuestMountState::kIdle;
};

}  // namespace zerodroid::gsi
