// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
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
    return true;
  }

  void put16(std::size_t offset, std::uint16_t value) {
    bytes_[offset] = static_cast<std::uint8_t>(value);
    bytes_[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
  }

  void put32(std::size_t offset, std::uint32_t value) {
    for (unsigned int i = 0; i < 4; ++i) {
      bytes_[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    }
  }

  void put_text(std::size_t offset, const std::string& value) {
    for (std::size_t i = 0; i < value.size(); ++i) bytes_[offset + i] = value[i];
  }

 private:
  std::vector<std::uint8_t> bytes_;
};

void test_detects_valid_ext4_superblock() {
  MemoryImage image(16U * 1024U * 1024U);
  image.put32(1024 + 4, 4096);
  image.put32(1024 + 24, 2);
  image.put16(1024 + 56, 0xEF53);
  image.put_text(1024 + 120, "zerodroid");
  const auto result = GuestFilesystemImageProbe().inspect(image);
  assert(result.valid);
  assert(result.type == GuestFilesystemType::kExt4);
  assert(result.block_size == 4096);
  assert(result.block_count == 4096);
  assert(result.volume_name == "zerodroid");
}

void test_detects_valid_erofs_superblock() {
  MemoryImage image(16U * 1024U * 1024U);
  image.put32(1024, 0xE0F5E1E2);
  image.put32(1024 + 32, 4096);
  image.put_text(1024 + 60, "guest-system");
  image.put32(1024 + 12, 12);
  const auto result = GuestFilesystemImageProbe().inspect(image);
  assert(result.valid);
  assert(result.type == GuestFilesystemType::kErofs);
  assert(result.block_size == 4096);
  assert(result.block_count == 4096);
  assert(result.volume_name == "guest-system");
}

void test_rejects_unknown_and_truncated_images() {
  MemoryImage unknown(4096);
  MemoryImage truncated(1024 + 512);
  assert(!GuestFilesystemImageProbe().inspect(unknown).valid);
  assert(!GuestFilesystemImageProbe().inspect(truncated).valid);
}

void test_rejects_filesystem_larger_than_image() {
  MemoryImage image(2U * 1024U * 1024U);
  image.put32(1024 + 4, 8192);
  image.put32(1024 + 24, 2);
  image.put16(1024 + 56, 0xEF53);
  const auto result = GuestFilesystemImageProbe().inspect(image);
  assert(!result.valid);
}

void test_reads_ext4_64_bit_block_count() {
  MemoryImage image(32U * 1024U * 1024U);
  image.put32(1024 + 4, 4096);
  image.put32(1024 + 24, 2);
  image.put16(1024 + 56, 0xEF53);
  image.put32(1024 + 96, 0x80);
  image.put32(1024 + 0x150, 0);
  const auto result = GuestFilesystemImageProbe().inspect(image);
  assert(result.valid);
  assert(result.block_count == 4096);
}

}  // namespace

int main() {
  test_detects_valid_ext4_superblock();
  test_detects_valid_erofs_superblock();
  test_rejects_unknown_and_truncated_images();
  test_rejects_filesystem_larger_than_image();
  test_reads_ext4_64_bit_block_count();
  return 0;
}
