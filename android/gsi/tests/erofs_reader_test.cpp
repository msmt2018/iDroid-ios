// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/erofs_reader.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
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

  auto* dir = image.bytes.data() + kDirectoryData;
  image.write64(kDirectoryData, 1);
  image.write16(kDirectoryData + 8, 24);
  dir[10] = 2;
  dir[11] = 0;
  image.write64(kDirectoryData + 12, 1);
  image.write16(kDirectoryData + 20, 25);
  dir[22] = 1;
  dir[23] = 0;
  image.write64(kDirectoryData + 24, 1);
  image.write16(kDirectoryData + 32, 27);
  dir[34] = 1;
  dir[35] = 0;
  image.write64(kDirectoryData + 36, 1);
  image.write16(kDirectoryData + 44, 29);
  dir[46] = 1;
  dir[47] = 0;
  std::memcpy(dir + 24, "build.prop", 10);
  return image;
}

void test_open_and_read_flat_file_by_path() {
  auto image = make_image();
  zerodroid::gsi::ErofsReader reader(image);
  const auto opened = reader.open();
  assert(opened.valid);
  assert(opened.block_size == kBlock);
  assert(opened.root_nid == 0);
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

void test_rejects_invalid_root_and_truncated_image() {
  auto image = make_image();
  image.write16(1024 + 14, 4);
  image.bytes.resize(1024 + 128);
  zerodroid::gsi::ErofsReader reader(image);
  assert(!reader.open().valid);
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
  test_rejects_compressed_and_chunked_inode_layouts();
  test_rejects_incompatible_superblock_features();
  test_rejects_invalid_root_and_truncated_image();
  test_metadata_source_adapts_reader();
  return 0;
}
