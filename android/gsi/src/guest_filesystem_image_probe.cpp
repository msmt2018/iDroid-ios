// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <array>
#include <cstring>
#include <limits>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::uint64_t kSuperblockOffset = 1024;
constexpr std::size_t kSuperblockBytes = 1024;
constexpr std::uint16_t kExt4Magic = 0xEF53;
constexpr std::uint32_t kErofsMagic = 0xE0F5E1E2;
constexpr std::uint32_t kExt4Incompat64Bit = 0x0080;

std::uint16_t read_u16(const std::uint8_t* data, std::size_t offset) {
  return static_cast<std::uint16_t>(data[offset]) |
         static_cast<std::uint16_t>(
             static_cast<std::uint16_t>(data[offset + 1]) << 8U);
}

std::uint32_t read_u32(const std::uint8_t* data, std::size_t offset) {
  return static_cast<std::uint32_t>(data[offset]) |
         (static_cast<std::uint32_t>(data[offset + 1]) << 8U) |
         (static_cast<std::uint32_t>(data[offset + 2]) << 16U) |
         (static_cast<std::uint32_t>(data[offset + 3]) << 24U);
}

std::uint64_t read_u64(const std::uint8_t* data, std::size_t offset) {
  return static_cast<std::uint64_t>(read_u32(data, offset)) |
         (static_cast<std::uint64_t>(read_u32(data, offset + 4)) << 32U);
}

std::string read_volume_name(const std::uint8_t* data, std::size_t offset,
                             std::size_t length) {
  std::size_t end = 0;
  while (end < length && data[offset + end] != 0) ++end;
  return std::string(reinterpret_cast<const char*>(data + offset), end);
}

GuestFilesystemInfo failure(std::string message) {
  GuestFilesystemInfo result;
  result.error = std::move(message);
  return result;
}

}  // namespace

GuestFilesystemInfo GuestFilesystemImageProbe::inspect(
    const GuestImageSource& source) const {
  if (limits_.minimum_block_size == 0 ||
      limits_.maximum_block_size < limits_.minimum_block_size ||
      limits_.maximum_filesystem_bytes == 0) {
    return failure("Filesystem probe limits are invalid");
  }
  if (source.size() < kSuperblockOffset + kSuperblockBytes) {
    return failure("Image is too small to contain a filesystem superblock");
  }

  std::array<std::uint8_t, kSuperblockBytes> superblock{};
  std::string read_error;
  if (!source.read_at(kSuperblockOffset, superblock.data(),
                      superblock.size(), read_error)) {
    return failure(read_error.empty() ? "Unable to read filesystem superblock"
                                      : std::move(read_error));
  }

  GuestFilesystemInfo result;
  const std::uint16_t ext4_magic = read_u16(superblock.data(), 56);
  const std::uint32_t erofs_magic = read_u32(superblock.data(), 0);

  if (ext4_magic == kExt4Magic) {
    result.type = GuestFilesystemType::kExt4;
    const std::uint32_t log_block_size = read_u32(superblock.data(), 24);
    if (log_block_size > 6) {
      return failure("ext4 superblock has an unsupported block-size exponent");
    }
    result.block_size = 1024U << log_block_size;
    std::uint64_t blocks = read_u32(superblock.data(), 4);
    const std::uint32_t incompat = read_u32(superblock.data(), 96);
    if ((incompat & kExt4Incompat64Bit) != 0) {
      blocks |= static_cast<std::uint64_t>(
                    read_u32(superblock.data(), 0x150))
                << 32U;
    }
    result.block_count = blocks;
    result.volume_name = read_volume_name(superblock.data(), 120, 16);
  } else if (erofs_magic == kErofsMagic) {
    result.type = GuestFilesystemType::kErofs;
    const std::uint8_t block_size_bits = superblock[12];
    if (block_size_bits >= 32) {
      return failure("EROFS superblock has an invalid block-size exponent");
    }
    result.block_size = 1U << block_size_bits;
    result.block_count = read_u32(superblock.data(), 32);
    result.volume_name = read_volume_name(superblock.data(), 60, 16);
  } else {
    return failure("Image does not contain a recognized ext4 or EROFS superblock");
  }

  if (result.block_size < limits_.minimum_block_size ||
      result.block_size > limits_.maximum_block_size) {
    return failure("Filesystem block size is outside configured limits");
  }
  if (result.block_count == 0 ||
      result.block_count >
          std::numeric_limits<std::uint64_t>::max() / result.block_size) {
    return failure("Filesystem block count is zero or overflows byte size");
  }
  result.filesystem_bytes = result.block_count * result.block_size;
  if (result.filesystem_bytes > limits_.maximum_filesystem_bytes) {
    return failure("Filesystem exceeds configured maximum image size");
  }
  if (result.filesystem_bytes > source.size()) {
    return failure("Filesystem block range extends beyond the image");
  }

  result.valid = true;
  return result;
}

}  // namespace zerodroid::gsi
