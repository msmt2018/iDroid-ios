// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/erofs_reader.h"
#include "zerodroid/gsi/crc32c.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

class MemoryImage final : public zerodroid::gsi::GuestImageSource {
 public:
  explicit MemoryImage(std::size_t size) : bytes(size, 0) {}
  std::uint64_t size() const noexcept override { return bytes.size(); }
  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes.size() || length > bytes.size() - offset) {
      error = "out of bounds";
      return false;
    }
    std::memcpy(destination, bytes.data() + offset, length);
    return true;
  }
  void write16(std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
  }
  void write32(std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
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

constexpr std::size_t kBlock = 4096;
constexpr std::size_t kMeta = 2 * kBlock;
constexpr std::size_t kRootInode = kMeta;
constexpr std::size_t kFileInode = kMeta + 32;
constexpr std::size_t kDirectoryData = 4 * kBlock;
constexpr std::size_t kFileData = 5 * kBlock;

MemoryImage make_image() {
  MemoryImage image(8 * kBlock);
  image.write32(1024, 0xE0F5E1E2U);
  image.bytes[1024 + 12] = 12;
  image.write16(1024 + 14, 0);
  image.write32(1024 + 36, 8);
  image.write32(1024 + 40, 2);
  std::memcpy(image.bytes.data() + 1024 + 64, "zerodroid", 9);

  image.write16(kRootInode, 0x0000);
  image.write16(kRootInode + 4, 0040755);
  image.write32(kRootInode + 8, kBlock);
  image.write32(kRootInode + 16, 4);

  image.write16(kFileInode, 0x0000);
  image.write16(kFileInode + 4, 0100644);
  image.write32(kFileInode + 8, 5);
  image.write32(kFileInode + 16, 5);

  const std::string file_content = "hello";
  std::memcpy(image.bytes.data() + kFileData, file_content.data(),
              file_content.size());

  image.write64(kDirectoryData, 1);
  image.write16(kDirectoryData + 8, 12);
  image.bytes[kDirectoryData + 10] = 1;
  image.bytes[kDirectoryData + 11] = 0;
  std::memcpy(image.bytes.data() + kDirectoryData + 12, "build.prop", 10);
  return image;
}

void finalize_erofs_superblock_checksum(MemoryImage& image) {
  image.write32(1024 + 8, 0x00000001U);
  image.write32(1024 + 4, 0);
  const std::uint32_t checksum = zerodroid::gsi::crc32c(
      0x5045B54AU, image.bytes.data() + 1024 + 8,
      kBlock - 1024U - 8U);
  image.write32(1024 + 4, checksum);
}

void test_verifies_compatible_superblock_checksum() {
  auto image = make_image();
  finalize_erofs_superblock_checksum(image);
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);

  image.bytes[1024 + 256] ^= 0x40U;
  zerodroid::gsi::ErofsReader corrupted(image);
  const auto opened = corrupted.open();
  assert(!opened.valid);
  assert(opened.error.find("checksum mismatch") != std::string::npos);
}

void test_open_and_read_flat_file_by_path() {
  auto image = make_image();
  zerodroid::gsi::ErofsReader reader(image);
  const auto opened = reader.open();
  assert(opened.valid);
  assert(opened.block_size == kBlock);
  assert(opened.root_nid == 0);
  const auto directory = reader.read_directory(0);
  assert(directory.success);
  assert(directory.entries.size() == 1);
  assert(directory.entries.front().name == "build.prop");
  const auto file = reader.read_file("/build.prop", 16);
  assert(file.success);
  assert(std::string(file.bytes.begin(), file.bytes.end()) == "hello");
}

void test_rejects_compressed_and_chunked_inode_layouts() {
  auto image = make_image();
  image.write16(kFileInode, 0x0002);
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);
  std::string error;
  assert(!reader.get_node(1, error).has_value());
  assert(error.find("unsupported") != std::string::npos);
}

void test_rejects_incompatible_superblock_features() {
  auto image = make_image();
  image.write32(1024 + 0x50, 1);
  zerodroid::gsi::ErofsReader reader(image);
  assert(!reader.open().valid);
}

void test_rejects_data_outside_declared_filesystem_even_if_source_has_trailing_bytes() {
  auto image = make_image();
  image.bytes.resize(9 * kBlock, 0);
  image.write32(kFileInode + 16, 8);
  image.write_string(8 * kBlock, "extra");
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);
  const auto file = reader.read_file(1, 0, 8);
  assert(!file.success);
  assert(file.error.find("filesystem") != std::string::npos);
}

void test_rejects_inline_tail_crossing_metadata_block() {
  auto image = make_image();
  const std::size_t inode = kMeta + 126U * 32U;
  image.write16(inode, 0x0004);
  image.write16(inode + 2, 1);
  image.write16(inode + 4, 0100644);
  image.write32(inode + 8, 32);
  image.write32(inode + 16, 0);
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);
  std::string error;
  assert(!reader.get_node(126, error).has_value());
  assert(error.find("metadata block") != std::string::npos);
}

void test_metadata_source_handles_empty_file() {
  auto image = make_image();
  image.write32(kFileInode + 8, 0);
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);
  zerodroid::gsi::ErofsMetadataSource source(reader);
  std::string error;
  const auto text = source.read_text_file("/build.prop", 32, error);
  assert(text.has_value());
  assert(text->empty());
}

void test_rejects_invalid_root_and_truncated_image() {
  auto image = make_image();
  image.write16(1024 + 14, 4);
  image.bytes.resize(1024 + 128);
  zerodroid::gsi::ErofsReader reader(image);
  assert(!reader.open().valid);
}


void write_erofs_inode(MemoryImage& image, std::uint64_t nid,
                       std::uint16_t mode, std::uint32_t size,
                       std::uint32_t start_block) {
  const std::size_t offset = kMeta + static_cast<std::size_t>(nid) * 32U;
  image.write16(offset, 0);
  image.write16(offset + 2, 0);
  image.write16(offset + 4, mode);
  image.write32(offset + 8, size);
  image.write32(offset + 16, start_block);
}

void write_erofs_directory(MemoryImage& image, std::uint32_t block,
                           const std::vector<std::pair<std::uint64_t, std::string>>& entries) {
  const std::size_t base = static_cast<std::size_t>(block) * kBlock;
  const std::size_t names_offset = entries.size() * 12U;
  std::size_t name_cursor = names_offset;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const std::size_t entry = base + i * 12U;
    image.write64(entry, entries[i].first);
    image.write16(entry + 8, static_cast<std::uint16_t>(name_cursor));
    image.bytes[entry + 10] =
        entries[i].second == "system" || entries[i].second == "etc" ||
                entries[i].second == "vintf"
            ? 2
            : 1;
    image.bytes[entry + 11] = 0;
    image.write_string(base + name_cursor, entries[i].second);
    name_cursor += entries[i].second.size();
    if (i + 1 == entries.size()) image.bytes[base + name_cursor] = 0;
  }
}

MemoryImage make_android_metadata_image() {
  MemoryImage image(16 * kBlock);
  image.write32(1024, 0xE0F5E1E2U);
  image.bytes[1024 + 12] = 12;
  image.write16(1024 + 14, 0);
  image.write32(1024 + 36, 16);
  image.write32(1024 + 40, 2);

  write_erofs_inode(image, 0, 0040755, kBlock, 4);
  write_erofs_inode(image, 1, 0040755, kBlock, 5);
  write_erofs_inode(image, 2, 0040755, kBlock, 6);
  write_erofs_inode(image, 3, 0040755, kBlock, 7);
  const std::string manifest = "<manifest version=\"1.0\"></manifest>";
  const std::string build_prop =
      "ro.build.version.release=14\n"
      "ro.build.version.sdk=34\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=google/test/test:14/UP1A/1:user/release-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\n"
      "ro.treble.enabled=true\n";
  write_erofs_inode(image, 4, 0100644, static_cast<std::uint32_t>(manifest.size()), 8);
  write_erofs_inode(image, 5, 0100644, static_cast<std::uint32_t>(build_prop.size()), 9);
  write_erofs_directory(image, 4, {{1, "system"}, {5, "build.prop"}});
  write_erofs_directory(image, 5, {{2, "etc"}});
  write_erofs_directory(image, 6, {{3, "vintf"}});
  write_erofs_directory(image, 7, {{4, "manifest.xml"}});
  image.write_string(8 * kBlock, manifest);
  image.write_string(9 * kBlock, build_prop);
  return image;
}

void test_analyzer_reads_metadata_from_erofs_image() {
  auto image = make_android_metadata_image();
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);
  zerodroid::gsi::ErofsMetadataSource metadata(reader);
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto analysis = analyzer.analyze(metadata);
  assert(analysis.errors.empty());
  assert(analysis.release.major == 14);
  assert(analysis.release.api_level == 34);
  assert(analysis.gsi_compatibility_indicated);
  assert(analysis.usable_for_descriptor_validation());
}

void test_metadata_source_adapts_reader() {
  auto image = make_image();
  zerodroid::gsi::ErofsReader reader(image);
  assert(reader.open().valid);
  zerodroid::gsi::ErofsMetadataSource source(reader);
  std::string error;
  const auto text = source.read_text_file("/build.prop", 32, error);
  assert(text.has_value());
  assert(*text == "hello");
}

}  // namespace

int main() {
  test_open_and_read_flat_file_by_path();
  test_verifies_compatible_superblock_checksum();
  test_rejects_compressed_and_chunked_inode_layouts();
  test_rejects_incompatible_superblock_features();
  test_rejects_invalid_root_and_truncated_image();
  test_rejects_data_outside_declared_filesystem_even_if_source_has_trailing_bytes();
  test_rejects_inline_tail_crossing_metadata_block();
  test_metadata_source_handles_empty_file();
  test_metadata_source_adapts_reader();
  test_analyzer_reads_metadata_from_erofs_image();
  return 0;
}
