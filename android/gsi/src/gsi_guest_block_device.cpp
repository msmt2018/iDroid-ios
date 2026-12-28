// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_block_device.h"

#include <limits>

namespace zerodroid::gsi {

GsiGuestBlockDevice::GsiGuestBlockDevice(
    const GuestImageSource& image) noexcept
    : image_(image) {}

std::uint64_t GsiGuestBlockDevice::block_count() const noexcept {
  const std::uint64_t size = image_.size();
  return size / kLogicalBlockSize +
         (size % kLogicalBlockSize == 0 ? 0U : 1U);
}

std::uint64_t GsiGuestBlockDevice::image_size_bytes() const noexcept {
  return image_.size();
}

bool GsiGuestBlockDevice::read_blocks(
    std::uint64_t first_block, std::uint32_t count, void* destination,
    std::size_t destination_capacity, std::string& error) const {
  if (count == 0) {
    error = "Block read must contain at least one block";
    return false;
  }
  if (destination == nullptr) {
    error = "Block read destination is null";
    return false;
  }
  if (static_cast<std::uint64_t>(count) >
      std::numeric_limits<std::size_t>::max() / kLogicalBlockSize) {
    error = "Block read length overflows address space";
    return false;
  }
  const std::size_t length =
      static_cast<std::size_t>(count) * kLogicalBlockSize;
  if (destination_capacity < length) {
    error = "Block read destination capacity is too small";
    return false;
  }
  if (first_block > block_count() ||
      static_cast<std::uint64_t>(count) > block_count() - first_block) {
    error = "Block read is outside the image";
    return false;
  }
  const std::uint64_t offset =
      first_block * static_cast<std::uint64_t>(kLogicalBlockSize);
  if (offset > image_.size() || length > image_.size() - offset) {
    error = "Block read reaches a partial final logical block";
    return false;
  }
  if (!image_.read_at(offset, destination, length, error)) return false;
  error.clear();
  return true;
}

bool GsiGuestBlockDevice::write_blocks(
    std::uint64_t first_block, std::uint32_t count, const void* source,
    std::size_t source_size, std::string& error) const noexcept {
  (void)first_block;
  (void)count;
  (void)source;
  (void)source_size;
  error = "Guest GSI block devices are read-only";
  return false;
}

}  // namespace zerodroid::gsi
