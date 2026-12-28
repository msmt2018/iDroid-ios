// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_system_image_set.h"
#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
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
  std::string_view generation_id() const noexcept override { return "memory-set-1"; }
  const std::vector<std::string>& partition_names() const noexcept override {
    return names_;
  }
  const std::vector<GsiPartitionManifestEntry>& partition_descriptors()
      const noexcept override { return descriptors_; }
  std::unique_ptr<GuestImageSource> open_partition(
      std::string_view name, std::string& error) const override {
    for (std::size_t i = 0; i < descriptors_.size(); ++i) {
      if (descriptors_[i].partition_name == name) {
        auto copy = std::make_unique<MemoryImage>(*images_[i]);
        error.clear();
        return copy;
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

std::unique_ptr<MemoryImage> make_ext4_image() {
  auto image = std::make_unique<MemoryImage>(16U * 1024U * 1024U);
  image->put32(1024 + 4, 4096);
  image->put32(1024 + 24, 2);
  image->put16(1024 + 56, 0xEF53);
  return image;
}

MemoryStore make_store(bool corrupt_digest = false) {
  auto system = make_ext4_image();
  const auto hash = digest(*system);
  std::vector<GsiPartitionManifestEntry> descriptors = {
      {"system", system->size(), FilesystemFormat::kExt4,
       corrupt_digest ? std::string(64, '0') : hash}};
  std::vector<std::unique_ptr<MemoryImage>> images;
  images.push_back(std::move(system));
  return MemoryStore(std::make_unique<MemorySnapshot>(
      std::move(descriptors), std::move(images)));
}

void test_opens_verified_immutable_image_set() {
  auto store = make_store();
  std::string error;
  auto images = GsiGuestSystemImageSet::open(store, error);
  assert(images != nullptr);
  assert(images->generation_id() == "memory-set-1");
  assert(images->partitions().size() == 1);
  const auto* system = images->find_partition("system");
  assert(system != nullptr);
  assert(system->filesystem.valid);
  assert(system->filesystem.type == GuestFilesystemType::kExt4);
  assert(system->descriptor.filesystem_format == FilesystemFormat::kExt4);
  assert(images->find_partition("vendor") == nullptr);
}

void test_rejects_digest_mismatch_before_guest_startup() {
  auto store = make_store(true);
  std::string error;
  assert(GsiGuestSystemImageSet::open(store, error) == nullptr);
  assert(error == "system: SHA-256 verification failed before guest startup");
}

}  // namespace

int main() {
  test_opens_verified_immutable_image_set();
  test_rejects_digest_mismatch_before_guest_startup();
  return 0;
}
