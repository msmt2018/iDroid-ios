// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_mount_coordinator.h"

#include <array>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::array<std::string_view, 5> kMountOrder = {
    "system", "vendor", "system_ext", "product", "odm"};

}  // namespace

GsiGuestMountResourceSet::GsiGuestMountResourceSet(
    std::shared_ptr<GsiGuestSystemImageSet> image_set)
    : image_set_(std::move(image_set)) {}

std::string_view GsiGuestMountResourceSet::generation_id() const noexcept {
  return image_set_ ? image_set_->generation_id() : std::string_view{};
}

std::size_t GsiGuestMountResourceSet::size() const noexcept {
  return mounted_.size();
}

const GsiGuestMountResource& GsiGuestMountResourceSet::at(
    std::size_t index) const {
  return mounted_.at(index);
}

GsiGuestMountResource& GsiGuestMountResourceSet::at(std::size_t index) {
  return mounted_.at(index);
}

void GsiGuestMountResourceSet::pop_back() noexcept {
  if (!mounted_.empty()) mounted_.pop_back();
}

bool GsiGuestMountResourceSet::empty() const noexcept {
  return mounted_.empty();
}

GsiGuestMountCoordinator::GsiGuestMountCoordinator(
    std::unique_ptr<GsiGuestSystemImageSet> image_set,
    GsiGuestMountBackend& backend)
    : resources_(std::make_shared<GsiGuestMountResourceSet>(
          std::shared_ptr<GsiGuestSystemImageSet>(std::move(image_set)))),
      backend_(backend) {}

GsiGuestMountCoordinator::~GsiGuestMountCoordinator() {
  std::string ignored;
  if (!unmount(ignored)) {
    transfer_failed_resources_to_backend();
  }
}

void GsiGuestMountCoordinator::transfer_failed_resources_to_backend() noexcept {
  if (resources_ && !resources_->empty()) {
    backend_.retain_failed_mounts(resources_);
    resources_.reset();
  }
}

std::string GsiGuestMountCoordinator::mount_point_for(
    std::string_view partition_name) {
  return "/guest/" + std::string(partition_name);
}

bool GsiGuestMountCoordinator::mount(std::string& error) {
  if (!resources_ || !resources_->image_set_) {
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
      const auto* partition = resources_->image_set_->find_partition(name);
      if (partition == nullptr) continue;

      auto block_device =
          std::make_unique<GsiGuestBlockDevice>(*partition->image);
      const auto mount_point = mount_point_for(name);
      resources_->mounted_.push_back(
          {std::string(name), mount_point, std::move(block_device), nullptr});
      std::unique_ptr<GsiGuestMountHandle> handle;
      try {
        handle = backend_.mount_read_only(
            name, mount_point, *resources_->mounted_.back().block_device, error);
      } catch (...) {
        // The backend contract guarantees that a failed/throwing mount did
        // not create a live mount. Remove the placeholder before rollback,
        // which only operates on resources with valid mount handles.
        resources_->mounted_.pop_back();
        throw;
      }
      if (!handle) {
        resources_->mounted_.pop_back();
        if (error.empty()) {
          error = "Backend failed to mount " + std::string(name);
        }
        std::string rollback_error;
        if (!rollback(rollback_error)) {
          error += "; rollback incomplete: " + rollback_error;
        }
        return false;
      }
      resources_->mounted_.back().handle = std::move(handle);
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
  while (resources_ && !resources_->mounted_.empty()) {
    auto& resource = resources_->mounted_.back();
    std::string unmount_error;
    if (!backend_.unmount(*resource.handle, unmount_error)) {
      success = false;
      if (first_error.empty()) {
        first_error = resource.partition_name + ": " +
                      (unmount_error.empty() ? "unmount failed" : unmount_error);
      }
      break;
    }
    resources_->mounted_.pop_back();
  }
  state_ = !resources_ || resources_->mounted_.empty()
               ? GsiGuestMountState::kIdle
               : GsiGuestMountState::kCleanupRequired;
  error = std::move(first_error);
  return success;
}

bool GsiGuestMountCoordinator::unmount(std::string& error) noexcept {
  if (!resources_ || resources_->mounted_.empty()) {
    state_ = GsiGuestMountState::kIdle;
    error.clear();
    return true;
  }

  state_ = GsiGuestMountState::kUnmounting;
  bool success = true;
  std::string first_error;
  while (!resources_->mounted_.empty()) {
    auto& resource = resources_->mounted_.back();
    std::string unmount_error;
    if (!backend_.unmount(*resource.handle, unmount_error)) {
      success = false;
      if (first_error.empty()) {
        first_error = resource.partition_name + ": " +
                      (unmount_error.empty() ? "unmount failed" : unmount_error);
      }
      break;
    }
    resources_->mounted_.pop_back();
  }
  state_ = resources_->mounted_.empty() ? GsiGuestMountState::kIdle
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
  if (!resources_) return result;
  result.reserve(resources_->mounted_.size());
  for (const auto& resource : resources_->mounted_) {
    result.push_back({resource.partition_name, resource.mount_point});
  }
  return result;
}

std::string_view GsiGuestMountCoordinator::generation_id() const noexcept {
  return resources_ ? resources_->generation_id() : std::string_view{};
}

}  // namespace zerodroid::gsi
