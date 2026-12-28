// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_block_device.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace zerodroid::gsi {
namespace {

class MemoryImage final : public GuestImageSource {
 public:
  explicit MemoryImage(std::size_t size) : bytes_(size) {
    for (std::size_t i = 0; i < bytes_.size(); ++i) {
      bytes_[i] = static_cast<std::uint8_t>(i & 0xffU);
    }
  }

  std::uint64_t size() const noexcept override { return bytes_.size(); }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes_.size() || length > bytes_.size() - offset) {
      error = "out of range";
      return false;
    }
    std::memcpy(destination, bytes_.data() + offset, length);
    error.clear();
    return true;
  }

 private:
  std::vector<std::uint8_t> bytes_;
};

void test_reads_aligned_blocks() {
  MemoryImage image(2048);
  GsiGuestBlockDevice device(image);
  std::array<std::uint8_t, 1024> output{};
  std::string error;
  assert(device.block_count() == 4);
  assert(device.read_blocks(1, 2, output.data(), output.size(), error));
  assert(output.front() == 0);
  assert(output[1] == 1);
  assert(output.back() == 255);
  assert(error.empty());
}

void test_rejects_out_of_range_and_small_buffer() {
  MemoryImage image(2048);
  GsiGuestBlockDevice device(image);
  std::array<std::uint8_t, 512> output{};
  std::string error;
  assert(!device.read_blocks(4, 1, output.data(), output.size(), error));
  assert(!error.empty());
  assert(!device.read_blocks(0, 2, output.data(), output.size(), error));
}

void test_rejects_partial_final_block() {
  MemoryImage image(513);
  GsiGuestBlockDevice device(image);
  std::array<std::uint8_t, 1024> output{};
  std::string error;
  assert(device.block_count() == 2);
  assert(!device.read_blocks(1, 1, output.data(), output.size(), error));
}

void test_is_read_only() {
  MemoryImage image(1024);
  GsiGuestBlockDevice device(image);
  std::array<std::uint8_t, 512> input{};
  std::string error;
  assert(!device.write_blocks(0, 1, input.data(), input.size(), error));
  assert(error == "Guest GSI block devices are read-only");
}

}  // namespace
}  // namespace zerodroid::gsi

int main() {
  zerodroid::gsi::test_reads_aligned_blocks();
  zerodroid::gsi::test_rejects_out_of_range_and_small_buffer();
  zerodroid::gsi::test_rejects_partial_final_block();
  zerodroid::gsi::test_is_read_only();
  return 0;
}
