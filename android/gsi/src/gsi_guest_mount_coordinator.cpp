// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_mount_coordinator.h"

#include <array>
#include <exception>
#include <string>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::array<std::string_view, 5> kMountOrder = {
    "system", "vendor", "system_ext", "product", "odm"};

}  // namespace

GsiGuestMountCoordinator::GsiGuestMountCoordinator(
    std::unique_ptr<GsiGuestSystemImageSet> image_set,
    GsiGuestMountBackend& backend)
    : image_set_(std::move(image_set)), backend_(backend) {}

GsiGuestMountCoordinator::~GsiGuestMountCoordinator() {
  std::string ignored;
  static_cast<void>(unmount(ignored));
}

std::string GsiGuestMountCoordinator::mount_point_for(
    std::string_view partition_name) {
  return "/guest/" + std::string(partition_name);
}

bool GsiGuestMountCoordinator::mount(std::string& error) {
  if (!image_set_) {
    error = "Guest image set is not available";
    return false;
  }
  if (state_ == GsiGuestMountState::kMounted) {
    error.clear();
    return true;
  }
  if (state_ != GsiGuestMountState::kIdle) {
    error = "Guest mount coordinator requires cleanup before another mount";
    return false;
  }

  state_ = GsiGuestMountState::kMounting;
  try {
    for (const auto name : kMountOrder) {
      const auto* partition = image_set_->find_partition(name);
      if (partition == nullptr) continue;

      auto block_device =
          std::make_unique<GsiGuestBlockDevice>(*partition->image);
      const auto mount_point = mount_point_for(name);
      auto handle = backend_.mount_read_only(
          name, mount_point, *block_device, error);
      if (!handle) {
        if (error.empty()) error = "Backend failed to mount " + std::string(name);
        std::string rollback_error;
        if (!rollback(rollback_error)) {
          error += "; rollback incomplete: " + rollback_error;
        }
        return false;
      }

      mounted_.push_back(
          {std::string(name), mount_point, std::move(block_device),
           std::move(handle)});
    }
  } catch (const std::exception& exception) {
    error = std::string("Guest partition mount threw: ") + exception.what();
    std::string rollback_error;
    if (!rollback(rollback_error)) {
      error += "; rollback incomplete: " + rollback_error;
    }
    return false;
  } catch (...) {
    error = "Guest partition mount threw an unknown exception";
    std::string rollback_error;
    if (!rollback(rollback_error)) {
      error += "; rollback incomplete: " + rollback_error;
    }
    return false;
  }

  state_ = GsiGuestMountState::kMounted;
  error.clear();
  return true;
}

bool GsiGuestMountCoordinator::rollback(std::string& error) noexcept {
  state_ = GsiGuestMountState::kRollingBack;
  bool success = true;
  std::string first_error;
  while (!mounted_.empty()) {
    auto& resource = mounted_.back();
    std::string unmount_error;
    if (!backend_.unmount(*resource.handle, unmount_error)) {
      success = false;
      if (first_error.empty()) {
        first_error = resource.partition_name + ": " +
                      (unmount_error.empty() ? "unmount failed" : unmount_error);
      }
      break;
    }
    mounted_.pop_back();
  }
  state_ = mounted_.empty() ? GsiGuestMountState::kIdle
                            : GsiGuestMountState::kCleanupRequired;
  error = std::move(first_error);
  return success;
}

bool GsiGuestMountCoordinator::unmount(std::string& error) noexcept {
  if (mounted_.empty()) {
    state_ = GsiGuestMountState::kIdle;
    error.clear();
    return true;
  }

  state_ = GsiGuestMountState::kUnmounting;
  bool success = true;
  std::string first_error;
  while (!mounted_.empty()) {
    auto& resource = mounted_.back();
    std::string unmount_error;
    if (!backend_.unmount(*resource.handle, unmount_error)) {
      success = false;
      if (first_error.empty()) {
        first_error = resource.partition_name + ": " +
                      (unmount_error.empty() ? "unmount failed" : unmount_error);
      }
      break;
    }
    mounted_.pop_back();
  }
  state_ = mounted_.empty() ? GsiGuestMountState::kIdle
                            : GsiGuestMountState::kCleanupRequired;
  error = std::move(first_error);
  return success;
}

GsiGuestMountState GsiGuestMountCoordinator::state() const noexcept {
  return state_;
}

std::vector<GsiGuestMountedPartition>
GsiGuestMountCoordinator::mounted_partitions() const {
  std::vector<GsiGuestMountedPartition> result;
  result.reserve(mounted_.size());
  for (const auto& resource : mounted_) {
    result.push_back({resource.partition_name, resource.mount_point});
  }
  return result;
}

std::string_view GsiGuestMountCoordinator::generation_id() const noexcept {
  return image_set_ ? image_set_->generation_id() : std::string_view{};
}

}  // namespace zerodroid::gsi
