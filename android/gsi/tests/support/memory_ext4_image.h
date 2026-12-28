// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/ext4_reader.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi::test_support {

class MemoryExt4Image final : public GuestImageSource {
 public:
  explicit MemoryExt4Image(
      std::string build_prop =
          "ro.build.version.release=8.1\n"
          "ro.build.version.sdk=27\n"
          "ro.build.version.codename=REL\n"
          "ro.build.fingerprint=aosp/zerodroid/arm64:8.1.0/OPM1/123:userdebug/test-keys\n"
          "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
          "ro.product.cpu.abi=arm64-v8a\n"
          "ro.treble.enabled=false\n",
      std::string compatibility_matrix =
          "<compatibility-matrix version=\"2.0\" type=\"framework\"></compatibility-matrix>",
      std::string manifest = "<manifest version=\"1.0\"></manifest>",
      std::uint8_t fill = 0)
      : bytes(32U * kBlockSize, 0) {
    std::fill(bytes.begin() + 16U * kBlockSize, bytes.end(), fill);
    initialize_superblock();
    write_extent_inode(2, 0040755, kBlockSize, 8);
    write_extent_inode(3, 0100644, build_prop.size(), 9);
    write_extent_inode(4, 0040755, kBlockSize, 10);
    write_extent_inode(5, 0040755, kBlockSize, 11);
    write_extent_inode(6, 0100644, compatibility_matrix.size(), 12);
    write_extent_inode(7, 0100644, manifest.size(), 13);

    write_directory(8, {{3, 1, "build.prop"}, {4, 2, "etc"}});
    write_directory(10, {{5, 2, "vintf"}});
    write_directory(11, {{6, 1, "compatibility_matrix.xml"},
                         {7, 1, "manifest.xml"}});
    write_string(9U * kBlockSize, build_prop);
    write_string(12U * kBlockSize, compatibility_matrix);
    write_string(13U * kBlockSize, manifest);
  }

  explicit MemoryExt4Image(std::uint8_t fill)
      : MemoryExt4Image(
            "ro.build.version.release=8.1\n"
            "ro.build.version.sdk=27\n"
            "ro.build.version.codename=REL\n"
            "ro.build.fingerprint=aosp/zerodroid/arm64:8.1.0/OPM1/123:userdebug/test-keys\n"
            "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
            "ro.product.cpu.abi=arm64-v8a\n"
            "ro.treble.enabled=false\n",
            "<compatibility-matrix version=\"2.0\" type=\"framework\"></compatibility-matrix>",
            "<manifest version=\"1.0\"></manifest>", fill) {}

  std::uint64_t size() const noexcept override { return bytes.size(); }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes.size() || length > bytes.size() -
        static_cast<std::size_t>(offset)) {
      error = "memory ext4 image read out of bounds";
      return false;
    }
    if (length != 0) {
      std::memcpy(destination, bytes.data() + static_cast<std::size_t>(offset),
                  length);
    }
    return true;
  }

  void put16(std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
  }

  void put32(std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    }
  }

  std::vector<std::uint8_t> bytes;

 private:
  static constexpr std::size_t kBlockSize = 1024;
  static constexpr std::size_t kSuperblock = 1024;
  static constexpr std::size_t kGroupDescriptor = 2U * kBlockSize;
  static constexpr std::size_t kInodeTable = 3U * kBlockSize;

  void initialize_superblock() {
    put32(kSuperblock + 0x00, 32);
    put32(kSuperblock + 0x04, 32);
    put32(kSuperblock + 0x14, 1);
    put32(kSuperblock + 0x18, 0);
    put32(kSuperblock + 0x1C, 0);
    put32(kSuperblock + 0x20, 31);
    put32(kSuperblock + 0x28, 32);
    put16(kSuperblock + 0x38, 0xEF53);
    put16(kSuperblock + 0x3A, 1);
    put32(kSuperblock + 0x4C, 1);
    put16(kSuperblock + 0x58, 128);
    put32(kSuperblock + 0x60, 0x0002U | 0x0040U);
    put32(kSuperblock + 0x64, 0x0001U);
    write_string(kSuperblock + 0x78, "zerodroid");
    put16(kSuperblock + 0xFE, 32);
    put32(kGroupDescriptor + 8, 3);
  }

  void write_extent_inode(std::uint32_t inode, std::uint16_t mode,
                          std::uint64_t size, std::uint32_t physical_block) {
    const std::size_t offset =
        kInodeTable + static_cast<std::size_t>(inode - 1U) * 128U;
    put16(offset, mode);
    put32(offset + 4, static_cast<std::uint32_t>(size));
    put32(offset + 0x20, 0x00080000U);
    put16(offset + 0x28, 0xF30A);
    put16(offset + 0x2A, 1);
    put16(offset + 0x2C, 4);
    put16(offset + 0x2E, 0);
    put32(offset + 0x34, 0);
    put16(offset + 0x38, 1);
    put16(offset + 0x3A, 0);
    put32(offset + 0x3C, physical_block);
  }

  struct DirectoryItem {
    std::uint32_t inode;
    std::uint8_t type;
    std::string name;
  };

  void write_directory(std::uint32_t physical_block,
                       const std::vector<DirectoryItem>& items) {
    const std::size_t base =
        static_cast<std::size_t>(physical_block) * kBlockSize;
    std::size_t cursor = 0;
    for (std::size_t index = 0; index < items.size(); ++index) {
      const auto& item = items[index];
      const std::size_t minimum =
          (8U + item.name.size() + 3U) & ~std::size_t{3U};
      const std::size_t record_length =
          index + 1U == items.size() ? kBlockSize - cursor : minimum;
      put32(base + cursor, item.inode);
      put16(base + cursor + 4, static_cast<std::uint16_t>(record_length));
      bytes[base + cursor + 6] =
          static_cast<std::uint8_t>(item.name.size());
      bytes[base + cursor + 7] = item.type;
      write_string(base + cursor + 8, item.name);
      cursor += record_length;
    }
  }

  void write_string(std::size_t offset, std::string_view value) {
    if (!value.empty()) {
      std::memcpy(bytes.data() + offset, value.data(), value.size());
    }
  }
};

}  // namespace zerodroid::gsi::test_support
