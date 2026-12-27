// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/ext4_reader.h"
#include "zerodroid/gsi/crc32c.h"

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
                     const std::vector<DirectoryItem>& items,
                     bool metadata_csum = false) {
  const std::size_t base =
      static_cast<std::size_t>(physical_block) * kBlockSize;
  std::size_t cursor = 0;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto& item = items[i];
    const std::size_t minimum =
        (8U + item.name.size() + 3U) & ~static_cast<std::size_t>(3U);
    const std::size_t record_length =
        i + 1 == items.size()
            ? kBlockSize - cursor - (metadata_csum ? 12U : 0U)
            : minimum;
    image.write32(base + cursor, item.inode);
    image.write16(base + cursor + 4,
                  static_cast<std::uint16_t>(record_length));
    image.bytes[base + cursor + 6] =
        static_cast<std::uint8_t>(item.name.size());
    image.bytes[base + cursor + 7] = item.type;
    image.write_string(base + cursor + 8, item.name);
    cursor += record_length;
  }
  if (metadata_csum) {
    const std::size_t tail = base + kBlockSize - 12;
    image.write32(tail, 0);
    image.write16(tail + 4, 12);
    image.bytes[tail + 6] = 0;
    image.bytes[tail + 7] = 0xDE;
    image.write32(tail + 8, 0);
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

std::uint32_t test_crc32c_u32(std::uint32_t crc, std::uint32_t value) {
  const std::uint8_t bytes[4] = {
      static_cast<std::uint8_t>(value),
      static_cast<std::uint8_t>(value >> 8U),
      static_cast<std::uint8_t>(value >> 16U),
      static_cast<std::uint8_t>(value >> 24U)};
  return zerodroid::gsi::crc32c(crc, bytes, sizeof(bytes));
}

void finalize_metadata_csum_image(MemoryImage& image,
                                  bool explicit_checksum_seed = false,
                                  bool indexed_directory = false) {
  constexpr std::uint32_t seed_start = 0xFFFFFFFFU;
  image.write32(kSuper + 0x64, 0x0001U | 0x0400U);
  if (explicit_checksum_seed) {
    image.write32(kSuper + 0x60, 0x0002U | 0x0040U | 0x2000U);
    image.write32(kSuper + 0x270, 0x12345678U);
  }
  for (std::size_t i = 0; i < 16; ++i) {
    image.bytes[kSuper + 0x68 + i] = static_cast<std::uint8_t>(i + 1U);
  }
  image.bytes[kSuper + 0x175] = 1;
  const std::uint32_t seed =
      explicit_checksum_seed
          ? 0x12345678U
          : zerodroid::gsi::crc32c(seed_start,
                                   image.bytes.data() + kSuper + 0x68, 16);

  image.write16(kGroupDescriptor + 0x1E, 0);
  std::uint32_t descriptor_crc = test_crc32c_u32(seed, 0);
  descriptor_crc = zerodroid::gsi::crc32c(
      descriptor_crc, image.bytes.data() + kGroupDescriptor, 32);
  image.write16(kGroupDescriptor + 0x1E,
                static_cast<std::uint16_t>(descriptor_crc));

  for (std::uint32_t inode : {2U, 3U}) {
    const std::size_t offset =
        kInodeTable + static_cast<std::size_t>(inode - 1U) * 128U;
    image.write16(offset + 0x7C, 0);
    std::uint32_t inode_crc = test_crc32c_u32(seed, inode);
    inode_crc = test_crc32c_u32(inode_crc, 0);
    inode_crc = zerodroid::gsi::crc32c(inode_crc,
                                      image.bytes.data() + offset, 128);
    image.write16(offset + 0x7C,
                  static_cast<std::uint16_t>(inode_crc));
  }

  std::uint32_t root_seed = test_crc32c_u32(seed, 2);
  root_seed = test_crc32c_u32(root_seed, 0);
  if (indexed_directory) {
    const auto write_dx_checksum = [&](std::size_t block,
                                       std::size_t count_offset,
                                       std::uint16_t count,
                                       std::uint16_t limit) {
      const std::size_t tail = block + count_offset +
                               static_cast<std::size_t>(limit) * 8U;
      image.write32(tail, 0);
      image.write32(tail + 4, 0);
      std::uint32_t checksum = zerodroid::gsi::crc32c(
          root_seed, image.bytes.data() + block,
          count_offset + static_cast<std::size_t>(count) * 8U);
      checksum = zerodroid::gsi::crc32c(
          checksum, image.bytes.data() + tail, sizeof(std::uint32_t));
      const std::uint8_t zero[4] = {0, 0, 0, 0};
      checksum = zerodroid::gsi::crc32c(checksum, zero, sizeof(zero));
      image.write32(tail + 4, checksum);
    };
    write_dx_checksum(8 * kBlockSize, 32, 1, 123);
    write_dx_checksum(9 * kBlockSize, 8, 1, 126);
    const std::size_t leaf_tail = 10 * kBlockSize + kBlockSize - 12;
    image.write32(leaf_tail + 8,
                  zerodroid::gsi::crc32c(
                      root_seed, image.bytes.data() + 10 * kBlockSize,
                      kBlockSize - 12));
  } else {
    const std::size_t root_tail = 8 * kBlockSize + kBlockSize - 12;
    image.write32(root_tail + 8,
                  zerodroid::gsi::crc32c(
                      root_seed, image.bytes.data() + 8 * kBlockSize,
                      kBlockSize - 12));
  }

  image.write32(kSuper + 0x3FC,
                zerodroid::gsi::crc32c(seed_start, image.bytes.data() + kSuper,
                                       0x3FC));
}

MemoryImage make_metadata_csum_image(bool explicit_checksum_seed = false) {
  MemoryImage image(32 * kBlockSize);
  initialize_superblock(image);
  write_extent_inode(image, 2, 0040755, kBlockSize, 8);
  write_extent_inode(image, 3, 0100644, 5, 9);
  write_directory(image, 8, {{3, 1, "build.prop"}}, true);
  image.write_string(9 * kBlockSize, "hello");
  finalize_metadata_csum_image(image, explicit_checksum_seed);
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
  image.write16(root_inode + 0x38, 3);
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

MemoryImage make_metadata_csum_htree_image() {
  MemoryImage image(32 * kBlockSize);
  initialize_superblock(image);
  write_extent_inode(image, 2, 0040755, 3U * kBlockSize, 8);
  write_extent_inode(image, 3, 0100644, 5, 11);
  const std::size_t root_inode = kInodeTable + 1U * 128U;
  image.write32(root_inode + 0x20, 0x00080000U | 0x00001000U);
  image.write16(root_inode + 0x2A, 1);
  image.write16(root_inode + 0x2C, 4);
  image.write16(root_inode + 0x2E, 0);
  image.write16(root_inode + 0x38, 3);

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

  const std::size_t node = 9 * kBlockSize;
  image.write32(node, 0);
  image.write16(node + 4, static_cast<std::uint16_t>(kBlockSize));
  image.bytes[node + 6] = 0;
  image.bytes[node + 7] = 0;
  image.write16(node + 8, 126);
  image.write16(node + 10, 1);
  image.write32(node + 12, 0);
  image.write32(node + 16, 2);

  write_directory(image, 10, {{3, 1, "build.prop"}}, true);
  image.write_string(11 * kBlockSize, "hello");
  finalize_metadata_csum_image(image, false, true);
  return image;
}

void test_verifies_metadata_csum_external_extent_block() {
  auto image = make_basic_image();
  const std::size_t inode = kInodeTable + 2U * 128U;
  image.write32(inode + 4, 5);
  image.write16(inode + 0x2A, 1);
  image.write16(inode + 0x2C, 4);
  image.write16(inode + 0x2E, 1);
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
  finalize_metadata_csum_image(image);

  const std::uint32_t seed = zerodroid::gsi::crc32c(
      0xFFFFFFFFU, image.bytes.data() + kSuper + 0x68, 16);
  std::uint32_t inode_seed = test_crc32c_u32(seed, 3);
  inode_seed = test_crc32c_u32(inode_seed, 0);
  image.write32(15 * kBlockSize - 4,
                zerodroid::gsi::crc32c(inode_seed,
                                       image.bytes.data() + 14 * kBlockSize,
                                       kBlockSize - 4));
  Ext4Reader reader(image);
  assert(reader.open().valid);
  const auto file = reader.read_file(3, 0, 8);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "tree!");

  image.bytes[14 * kBlockSize + 12] ^= 0x01U;
  Ext4Reader corrupted(image);
  assert(corrupted.open().valid);
  assert(!corrupted.read_file(3, 0, 8).success);
}

void test_verifies_metadata_csum_htree_root_node_and_leaf() {
  auto image = make_metadata_csum_htree_image();
  Ext4Reader reader(image);
  assert(reader.open().valid);
  const auto directory = reader.read_directory(2);
  assert(directory.success);
  assert(directory.entries.size() == 1);
  assert(directory.entries.front().name == "build.prop");
  const auto file = reader.read_file("/build.prop", 16);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "hello");

  auto bad_root = make_metadata_csum_htree_image();
  bad_root.bytes[8 * kBlockSize + 36] ^= 0x01U;
  Ext4Reader bad_root_reader(bad_root);
  assert(bad_root_reader.open().valid);
  assert(!bad_root_reader.read_directory(2).success);

  auto bad_node = make_metadata_csum_htree_image();
  bad_node.bytes[9 * kBlockSize + 12] ^= 0x01U;
  Ext4Reader bad_node_reader(bad_node);
  assert(bad_node_reader.open().valid);
  assert(!bad_node_reader.read_directory(2).success);

  auto bad_leaf = make_metadata_csum_htree_image();
  bad_leaf.bytes[10 * kBlockSize + 8] ^= 0x01U;
  Ext4Reader bad_leaf_reader(bad_leaf);
  assert(bad_leaf_reader.open().valid);
  assert(!bad_leaf_reader.read_directory(2).success);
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

void test_rejects_journal_recovery() {
  auto recovery = make_basic_image();
  recovery.write32(kSuper + 0x60, 0x0002U | 0x0040U | 0x0004U);
  Ext4Reader recovery_reader(recovery);
  assert(!recovery_reader.open().valid);
}

void test_verifies_metadata_csum_superblock_gdt_inode_and_directory() {
  auto image = make_metadata_csum_image();
  Ext4Reader reader(image);
  assert(reader.open().valid);
  const auto directory = reader.read_directory(2);
  assert(directory.success);
  assert(directory.entries.size() == 1);
  assert(directory.entries.front().name == "build.prop");
  const auto file = reader.read_file("/build.prop", 16);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "hello");

  auto explicit_seed_image = make_metadata_csum_image(true);
  Ext4Reader explicit_seed_reader(explicit_seed_image);
  assert(explicit_seed_reader.open().valid);
  assert(explicit_seed_reader.read_directory(2).success);
  const auto explicit_seed_file =
      explicit_seed_reader.read_file("/build.prop", 16);
  assert(explicit_seed_file.success);

  auto bad_super = make_metadata_csum_image();
  bad_super.bytes[kSuper + 0x78] ^= 0x01U;
  Ext4Reader bad_super_reader(bad_super);
  assert(!bad_super_reader.open().valid);

  auto bad_descriptor = make_metadata_csum_image();
  bad_descriptor.bytes[kGroupDescriptor + 8] ^= 0x01U;
  Ext4Reader bad_descriptor_reader(bad_descriptor);
  assert(bad_descriptor_reader.open().valid);
  zerodroid::gsi::Ext4Node node;
  std::string error;
  assert(!bad_descriptor_reader.get_node(2, node, error));

  auto bad_inode = make_metadata_csum_image();
  bad_inode.bytes[kInodeTable + 128U + 0x0] ^= 0x01U;
  Ext4Reader bad_inode_reader(bad_inode);
  assert(bad_inode_reader.open().valid);
  error.clear();
  assert(!bad_inode_reader.get_node(2, node, error));

  auto bad_directory = make_metadata_csum_image();
  bad_directory.bytes[8 * kBlockSize + 8] ^= 0x01U;
  Ext4Reader bad_directory_reader(bad_directory);
  assert(bad_directory_reader.open().valid);
  assert(!bad_directory_reader.read_directory(2).success);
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
  test_rejects_journal_recovery();
  test_verifies_metadata_csum_superblock_gdt_inode_and_directory();
  test_verifies_metadata_csum_external_extent_block();
  test_verifies_metadata_csum_htree_root_node_and_leaf();
  test_rejects_directory_record_outside_block();
  test_rejects_non_absolute_and_parent_paths();
  return 0;
}
