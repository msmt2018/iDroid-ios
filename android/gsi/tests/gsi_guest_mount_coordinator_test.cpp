// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_mount_coordinator.h"
#include "zerodroid/gsi/sha256.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace zerodroid::gsi;

class MemoryImage final : public GuestImageSource {
 public:
  explicit MemoryImage(std::size_t size) : bytes_(size) {}
  std::uint64_t size() const noexcept override { return bytes_.size(); }
  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes_.size() || length > bytes_.size() - offset) {
      error = "out of bounds";
      return false;
    }
    std::memcpy(destination, bytes_.data() + offset, length);
    error.clear();
    return true;
  }
  void put16(std::size_t offset, std::uint16_t value) {
    bytes_[offset] = static_cast<std::uint8_t>(value);
    bytes_[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
  }
  void put32(std::size_t offset, std::uint32_t value) {
    for (unsigned int i = 0; i < 4; ++i)
      bytes_[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
  }
  const std::vector<std::uint8_t>& bytes() const noexcept { return bytes_; }
 private:
  std::vector<std::uint8_t> bytes_;
};

class MemorySnapshot final : public GsiGuestPartitionSetSnapshot {
 public:
  MemorySnapshot(std::vector<GsiPartitionManifestEntry> descriptors,
                 std::vector<std::unique_ptr<MemoryImage>> images)
      : descriptors_(std::move(descriptors)), images_(std::move(images)) {
    for (const auto& descriptor : descriptors_)
      names_.push_back(descriptor.partition_name);
  }
  std::string_view generation_id() const noexcept override { return "mount-test-set"; }
  const std::vector<std::string>& partition_names() const noexcept override {
    return names_;
  }
  const std::vector<GsiPartitionManifestEntry>& partition_descriptors()
      const noexcept override { return descriptors_; }
  std::unique_ptr<GuestImageSource> open_partition(
      std::string_view name, std::string& error) const override {
    for (std::size_t i = 0; i < descriptors_.size(); ++i) {
      if (descriptors_[i].partition_name == name) {
        error.clear();
        return std::make_unique<MemoryImage>(*images_[i]);
      }
    }
    error = "missing partition";
    return nullptr;
  }
 private:
  std::vector<GsiPartitionManifestEntry> descriptors_;
  std::vector<std::unique_ptr<MemoryImage>> images_;
  std::vector<std::string> names_;
};

class MemoryStore final : public GsiGuestPartitionStore {
 public:
  explicit MemoryStore(std::unique_ptr<GsiGuestPartitionSetSnapshot> snapshot)
      : snapshot_(std::move(snapshot)) {}
  std::unique_ptr<GsiGuestPartitionSetSnapshot> open_current_set(
      std::string& error) const override {
    error.clear();
    return std::move(snapshot_);
  }
 private:
  mutable std::unique_ptr<GsiGuestPartitionSetSnapshot> snapshot_;
};

std::string digest(const MemoryImage& image) {
  Sha256 sha;
  sha.update(image.bytes());
  return sha.finish();
}

MemoryStore make_store() {
  std::vector<GsiPartitionManifestEntry> descriptors;
  std::vector<std::unique_ptr<MemoryImage>> images;
  for (const std::string name : {"system", "vendor", "product"}) {
    auto image = std::make_unique<MemoryImage>(16U * 1024U * 1024U);
    image->put32(1024 + 4, 4096);
    image->put32(1024 + 24, 2);
    image->put16(1024 + 56, 0xEF53);
    descriptors.push_back(
        {name, image->size(), FilesystemFormat::kExt4, digest(*image)});
    images.push_back(std::move(image));
  }
  return MemoryStore(std::make_unique<MemorySnapshot>(
      std::move(descriptors), std::move(images)));
}

class TestHandle final : public GsiGuestMountHandle {};

class TestBackend final : public GsiGuestMountBackend {
 public:
  std::unique_ptr<GsiGuestMountHandle> mount_read_only(
      std::string_view name, std::string_view mount_point,
      const GsiGuestBlockDevice& device, std::string& error) override {
    assert(device.block_count() > 0);
    if (throw_mount == name) {
      throw std::runtime_error("injected mount exception");
    }
    if (fail_mount == name) {
      error = "injected mount failure";
      return nullptr;
    }
    mounted.emplace_back(name);
    mount_points.emplace_back(mount_point);
    error.clear();
    return std::make_unique<TestHandle>();
  }

  bool unmount(GsiGuestMountHandle&, std::string& error) noexcept override {
    ++unmount_calls;
    if (fail_unmount_call == unmount_calls) {
      error = "injected unmount failure";
      return false;
    }
    if (!mounted.empty()) mounted.pop_back();
    error.clear();
    return true;
  }

  void retain_failed_mounts(
      std::shared_ptr<GsiGuestMountResourceSet> resources) noexcept override {
    orphaned.push_back(std::move(resources));
  }

  bool retry_orphaned_mounts(std::string& error) noexcept override {
    for (auto set = orphaned.begin(); set != orphaned.end();) {
      auto& resources = **set;
      while (!resources.empty()) {
        auto& resource = resources.at(resources.size() - 1);
        std::string unmount_error;
        if (!unmount(*resource.handle, unmount_error)) {
          error = unmount_error;
          return false;
        }
        resources.pop_back();
      }
      set = orphaned.erase(set);
    }
    error.clear();
    return true;
  }

  std::size_t orphaned_mount_count() const noexcept {
    std::size_t count = 0;
    for (const auto& set : orphaned) count += set->size();
    return count;
  }

  std::string fail_mount;
  std::string throw_mount;
  int fail_unmount_call = -1;
  int unmount_calls = 0;
  std::vector<std::string> mounted;
  std::vector<std::string> mount_points;
  std::vector<std::shared_ptr<GsiGuestMountResourceSet>> orphaned;
};

std::unique_ptr<GsiGuestMountCoordinator> make_coordinator(
    TestBackend& backend) {
  auto store = make_store();
  std::string error;
  auto images = GsiGuestSystemImageSet::open(store, error);
  assert(images != nullptr);
  return std::make_unique<GsiGuestMountCoordinator>(
      std::move(images), backend);
}

void test_mounts_in_dependency_order_and_unmounts_in_reverse() {
  TestBackend backend;
  auto coordinator = make_coordinator(backend);
  std::string error;
  assert(coordinator->mount(error));
  assert(coordinator->state() == GsiGuestMountState::kMounted);
  assert((backend.mounted == std::vector<std::string>{"system", "vendor", "product"}));
  assert(coordinator->mounted_partitions().size() == 3);
  assert(coordinator->mount(error));
  assert(backend.mounted.size() == 3);
  assert(coordinator->unmount(error));
  assert(backend.mounted.empty());
  assert(coordinator->state() == GsiGuestMountState::kIdle);
}

void test_mount_failure_rolls_back_prior_partitions() {
  TestBackend backend;
  backend.fail_mount = "product";
  auto coordinator = make_coordinator(backend);
  std::string error;
  assert(!coordinator->mount(error));
  assert(error.find("injected mount failure") != std::string::npos);
  assert(backend.mounted.empty());
  assert(coordinator->state() == GsiGuestMountState::kIdle);
}

void test_backend_exception_removes_unmounted_placeholder_before_rollback() {
  TestBackend backend;
  backend.throw_mount = "product";
  auto coordinator = make_coordinator(backend);
  std::string error;
  assert(!coordinator->mount(error));
  assert(error.find("injected mount exception") != std::string::npos);
  assert((backend.mounted == std::vector<std::string>{"system", "vendor"}));
  assert(coordinator->mounted_partitions().empty());
  assert(coordinator->state() == GsiGuestMountState::kIdle);
}

void test_failed_rollback_retains_handle_for_retry() {
  TestBackend backend;
  backend.fail_mount = "product";
  backend.fail_unmount_call = 1;
  auto coordinator = make_coordinator(backend);
  std::string error;
  assert(!coordinator->mount(error));
  assert(coordinator->state() == GsiGuestMountState::kCleanupRequired);
  assert(coordinator->mounted_partitions().size() == 2);
  backend.fail_unmount_call = -1;
  assert(coordinator->unmount(error));
  assert(backend.mounted.empty());
  assert(coordinator->state() == GsiGuestMountState::kIdle);
}

void test_destructor_transfers_failed_mount_resources_to_backend() {
  TestBackend backend;
  backend.fail_unmount_call = 1;
  {
    auto coordinator = make_coordinator(backend);
    std::string error;
    assert(coordinator->mount(error));
    assert(coordinator->mounted_partitions().size() == 3);
  }
  assert(backend.orphaned_mount_count() == 3);
  assert(backend.mounted.size() == 3);
  backend.fail_unmount_call = -1;
  std::string error;
  assert(backend.retry_orphaned_mounts(error));
  assert(backend.orphaned_mount_count() == 0);
  assert(backend.mounted.empty());
}

void test_unmount_failure_keeps_resources_and_can_retry() {
  TestBackend backend;
  auto coordinator = make_coordinator(backend);
  std::string error;
  assert(coordinator->mount(error));
  backend.fail_unmount_call = 1;
  assert(!coordinator->unmount(error));
  assert(coordinator->state() == GsiGuestMountState::kCleanupRequired);
  assert(coordinator->mounted_partitions().size() == 3);
  backend.fail_unmount_call = -1;
  assert(coordinator->unmount(error));
  assert(backend.mounted.empty());
}

}  // namespace

int main() {
  test_mounts_in_dependency_order_and_unmounts_in_reverse();
  test_mount_failure_rolls_back_prior_partitions();
  test_backend_exception_removes_unmounted_placeholder_before_rollback();
  test_failed_rollback_retains_handle_for_retry();
  test_unmount_failure_keeps_resources_and_can_retry();
  test_destructor_transfers_failed_mount_resources_to_backend();
  return 0;
}
