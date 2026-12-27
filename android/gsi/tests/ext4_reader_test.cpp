// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/ext4_reader.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

using zerodroid::gsi::Ext4Reader;
using zerodroid::gsi::GuestImageSource;

constexpr std::size_t kBlockSize = 1024;
constexpr std::size_t kSuper = 1024;
constexpr std::size_t kGroupDescriptor = 2 * kBlockSize;
constexpr std::size_t kInodeTable = 3 * kBlockSize;
constexpr std::size_t kDirectoryBlockBase = 8 * kBlockSize;

class MemoryImage final : public GuestImageSource {
 public:
  explicit MemoryImage(std::size_t size) : bytes(size, 0) {}

  std::uint64_t size() const noexcept override { return bytes.size(); }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes.size() ||
        length > bytes.size() - static_cast<std::size_t>(offset)) {
      error = "memory image read out of bounds";
      return false;
    }
    if (length != 0) {
      std::memcpy(destination, bytes.data() + static_cast<std::size_t>(offset),
                  length);
    }
    return true;
  }

  void write16(std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
  }

  void write32(std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    }
  }

  void write64(std::size_t offset, std::uint64_t value) {
    write32(offset, static_cast<std::uint32_t>(value));
    write32(offset + 4, static_cast<std::uint32_t>(value >> 32U));
  }

  void write_string(std::size_t offset, std::string_view value) {
    std::memcpy(bytes.data() + offset, value.data(), value.size());
  }

  std::vector<std::uint8_t> bytes;
};

void initialize_superblock(MemoryImage& image) {
  image.write32(kSuper + 0x00, 32);
  image.write32(kSuper + 0x04, 32);
  image.write32(kSuper + 0x14, 1);
  image.write32(kSuper + 0x18, 0);
  image.write32(kSuper + 0x1C, 0);
  image.write32(kSuper + 0x20, 31);
  image.write32(kSuper + 0x28, 32);
  image.write16(kSuper + 0x38, 0xEF53);
  image.write16(kSuper + 0x3A, 1);
  image.write32(kSuper + 0x4C, 1);
  image.write16(kSuper + 0x58, 128);
  image.write32(kSuper + 0x60, 0x0002U | 0x0040U);
  image.write32(kSuper + 0x64, 0x0001U);
  image.write_string(kSuper + 0x78, "zerodroid");
  image.write16(kSuper + 0xFE, 32);

  image.write32(kGroupDescriptor + 8, 3);
}

void write_extent_inode(MemoryImage& image, std::uint32_t inode,
                        std::uint16_t mode, std::uint64_t size,
                        std::uint32_t physical_block) {
  const std::size_t offset =
      kInodeTable + static_cast<std::size_t>(inode - 1U) * 128U;
  image.write16(offset, mode);
  image.write32(offset + 4, static_cast<std::uint32_t>(size));
  image.write32(offset + 0x20, 0x00080000U);
  image.write16(offset + 0x28, 0xF30A);
  image.write16(offset + 0x2A, 1);
  image.write16(offset + 0x2C, 4);
  image.write16(offset + 0x2E, 0);
  image.write32(offset + 0x34, 0);
  image.write16(offset + 0x38, 1);
  image.write16(offset + 0x3A, 0);
  image.write32(offset + 0x3C, physical_block);
}

struct DirectoryItem {
  std::uint32_t inode;
  std::uint8_t type;
  std::string name;
};

void write_directory(MemoryImage& image, std::uint32_t physical_block,
                     const std::vector<DirectoryItem>& items) {
  const std::size_t base =
      static_cast<std::size_t>(physical_block) * kBlockSize;
  std::size_t cursor = 0;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto& item = items[i];
    const std::size_t minimum =
        (8U + item.name.size() + 3U) & ~static_cast<std::size_t>(3U);
    const std::size_t record_length =
        i + 1 == items.size() ? kBlockSize - cursor : minimum;
    image.write32(base + cursor, item.inode);
    image.write16(base + cursor + 4,
                  static_cast<std::uint16_t>(record_length));
    image.bytes[base + cursor + 6] =
        static_cast<std::uint8_t>(item.name.size());
    image.bytes[base + cursor + 7] = item.type;
    image.write_string(base + cursor + 8, item.name);
    cursor += record_length;
  }
}

MemoryImage make_basic_image() {
  MemoryImage image(32 * kBlockSize);
  initialize_superblock(image);
  write_extent_inode(image, 2, 0040755, kBlockSize, 8);
  write_extent_inode(image, 3, 0100644, 5, 9);
  write_directory(image, 8, {{3, 1, "build.prop"}});
  image.write_string(9 * kBlockSize, "hello");
  return image;
}

MemoryImage make_android_metadata_image() {
  MemoryImage image(32 * kBlockSize);
  initialize_superblock(image);

  write_extent_inode(image, 2, 0040755, kBlockSize, 8);
  write_extent_inode(image, 3, 0040755, kBlockSize, 9);
  write_extent_inode(image, 4, 0040755, kBlockSize, 10);
  write_extent_inode(image, 5, 0040755, kBlockSize, 11);
  const std::string manifest =
      "<manifest version=\"1.0\"></manifest>";
  const std::string build_prop =
      "ro.build.version.release=14\n"
      "ro.build.version.sdk=34\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=google/test/test:14/UP1A/1:user/release-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\n"
      "ro.treble.enabled=true\n";
  write_extent_inode(image, 6, 0100644, manifest.size(), 12);
  write_extent_inode(image, 7, 0100644, build_prop.size(), 13);

  write_directory(image, 8,
                  {{3, 2, "system"}, {7, 1, "build.prop"}});
  write_directory(image, 9, {{4, 2, "etc"}});
  write_directory(image, 10, {{5, 2, "vintf"}});
  write_directory(image, 11, {{6, 1, "manifest.xml"}});
  image.write_string(12 * kBlockSize, manifest);
  image.write_string(13 * kBlockSize, build_prop);
  return image;
}

void test_reads_flat_extent_file_by_absolute_path() {
  auto image = make_basic_image();
  Ext4Reader reader(image);
  const auto opened = reader.open();
  assert(opened.valid);
  assert(opened.block_size == kBlockSize);
  assert(opened.inode_size == 128);
  assert(opened.group_count == 1);

  const auto directory = reader.read_directory(2);
  assert(directory.success);
  assert(directory.entries.size() == 1);
  assert(directory.entries.front().name == "build.prop");

  const auto file = reader.read_file("/build.prop", 32);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "hello");
}

void test_reads_extent_tree_with_external_leaf() {
  auto image = make_basic_image();
  const std::size_t inode = kInodeTable + 2U * 128U;
  image.write32(inode + 4, 5);
  image.write16(inode + 0x2E, 1);
  image.write16(inode + 0x2A, 1);
  image.write16(inode + 0x2C, 4);
  image.write32(inode + 0x34, 0);
  image.write32(inode + 0x38, 14);
  image.write16(inode + 0x3C, 0);
  image.write16(14 * kBlockSize, 0xF30A);
  image.write16(14 * kBlockSize + 2, 1);
  image.write16(14 * kBlockSize + 4, 84);
  image.write16(14 * kBlockSize + 6, 0);
  image.write32(14 * kBlockSize + 12, 0);
  image.write16(14 * kBlockSize + 16, 1);
  image.write16(14 * kBlockSize + 18, 0);
  image.write32(14 * kBlockSize + 20, 15);
  image.write_string(15 * kBlockSize, "tree!");
  Ext4Reader reader(image);
  assert(reader.open().valid);
  const auto file = reader.read_file(3, 0, 8);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "tree!");
}

void test_enumerates_htree_indexed_directory_leaf_blocks() {
  auto image = make_basic_image();
  const std::size_t root_inode = kInodeTable + 1U * 128U;
  const std::size_t file_inode = kInodeTable + 2U * 128U;

  image.write32(root_inode + 4, 2U * kBlockSize);
  image.write32(root_inode + 0x20, 0x00080000U | 0x00001000U);
  image.write16(root_inode + 0x2A, 1);
  image.write16(root_inode + 0x2C, 4);
  image.write16(root_inode + 0x2E, 0);
  image.write16(root_inode + 0x38, 2);

  image.write32(file_inode + 0x3C, 10);
  image.write_string(10 * kBlockSize, "hello");

  const std::size_t root = 8 * kBlockSize;
  image.write32(root, 2);
  image.write16(root + 4, 12);
  image.bytes[root + 6] = 1;
  image.bytes[root + 7] = 2;
  image.write_string(root + 8, ".");
  image.write32(root + 12, 2);
  image.write16(root + 16, static_cast<std::uint16_t>(kBlockSize - 12));
  image.bytes[root + 18] = 2;
  image.bytes[root + 19] = 2;
  image.write_string(root + 20, "..");

  image.write32(root + 24, 0);
  image.bytes[root + 28] = 1;
  image.bytes[root + 29] = 8;
  image.bytes[root + 30] = 0;
  image.bytes[root + 31] = 0;
  image.write16(root + 32, 123);
  image.write16(root + 34, 1);
  image.write32(root + 36, 0);
  image.write32(root + 40, 1);

  write_directory(image, 9, {{3, 1, "build.prop"}});

  Ext4Reader reader(image);
  assert(reader.open().valid);
  const auto directory = reader.read_directory(2);
  assert(directory.success);
  assert(directory.entries.size() == 1);
  assert(directory.entries.front().name == "build.prop");
  const auto file = reader.read_file("/build.prop", 16);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "hello");
}

void test_analyzer_reads_metadata_from_ext4_image() {
  auto image = make_android_metadata_image();
  Ext4Reader reader(image);
  assert(reader.open().valid);
  zerodroid::gsi::Ext4MetadataSource metadata(reader);
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto analysis = analyzer.analyze(metadata);
  assert(analysis.errors.empty());
  assert(analysis.release.major == 14);
  assert(analysis.release.api_level == 34);
  assert(analysis.gsi_compatibility_indicated);
  assert(analysis.usable_for_descriptor_validation());
}

void test_rejects_journal_recovery_and_metadata_checksums() {
  auto recovery = make_basic_image();
  recovery.write32(kSuper + 0x60, 0x0002U | 0x0040U | 0x0004U);
  Ext4Reader recovery_reader(recovery);
  assert(!recovery_reader.open().valid);

  auto checksummed = make_basic_image();
  checksummed.write32(kSuper + 0x64, 0x0400U);
  Ext4Reader checksummed_reader(checksummed);
  assert(!checksummed_reader.open().valid);
}

void test_rejects_directory_record_outside_block() {
  auto image = make_basic_image();
  image.write16(8 * kBlockSize + 4, 0xFFFF);
  Ext4Reader reader(image);
  assert(reader.open().valid);
  const auto directory = reader.read_directory(2);
  assert(!directory.success);
}

void test_rejects_non_absolute_and_parent_paths() {
  auto image = make_basic_image();
  Ext4Reader reader(image);
  assert(reader.open().valid);
  assert(!reader.read_file("build.prop", 32).success);
  assert(!reader.read_file("/../build.prop", 32).success);
}

}  // namespace

int main() {
  test_reads_flat_extent_file_by_absolute_path();
  test_reads_extent_tree_with_external_leaf();
  test_analyzer_reads_metadata_from_ext4_image();
  test_enumerates_htree_indexed_directory_leaf_blocks();
  test_rejects_journal_recovery_and_metadata_checksums();
  test_rejects_directory_record_outside_block();
  test_rejects_non_absolute_and_parent_paths();
  return 0;
}
