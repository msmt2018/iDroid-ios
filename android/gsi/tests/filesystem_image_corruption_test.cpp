// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/erofs_reader.h"
#include "zerodroid/gsi/ext4_reader.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

class FileImage final : public zerodroid::gsi::GuestImageSource {
 public:
  explicit FileImage(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
      error_ = "unable to open image: " + path;
      return;
    }
    bytes_.assign(std::istreambuf_iterator<char>(input),
                  std::istreambuf_iterator<char>());
    if (input.bad()) error_ = "failed to read image: " + path;
  }

  std::uint64_t size() const noexcept override { return bytes_.size(); }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (!error_.empty()) {
      error = error_;
      return false;
    }
    if (offset > bytes_.size() ||
        length > bytes_.size() - static_cast<std::size_t>(offset)) {
      error = "image read is out of bounds";
      return false;
    }
    if (length != 0) {
      std::memcpy(destination, bytes_.data() + static_cast<std::size_t>(offset),
                  length);
    }
    return true;
  }

  bool flip(std::uint64_t offset, std::string& error) {
    if (offset >= bytes_.size()) {
      error = "corruption offset is outside image";
      return false;
    }
    bytes_[static_cast<std::size_t>(offset)] ^= 0x5AU;
    return true;
  }

  std::uint32_t u32(std::size_t offset) const {
    return static_cast<std::uint32_t>(bytes_[offset]) |
           (static_cast<std::uint32_t>(bytes_[offset + 1]) << 8U) |
           (static_cast<std::uint32_t>(bytes_[offset + 2]) << 16U) |
           (static_cast<std::uint32_t>(bytes_[offset + 3]) << 24U);
  }

  std::uint16_t u16(std::size_t offset) const {
    return static_cast<std::uint16_t>(bytes_[offset]) |
           static_cast<std::uint16_t>(
               static_cast<std::uint16_t>(bytes_[offset + 1]) << 8U);
  }

  const std::string& error() const noexcept { return error_; }

 private:
  std::vector<std::uint8_t> bytes_;
  std::string error_;
};

int fail(const std::string& message) {
  std::cerr << message << '\n';
  return 1;
}

int test_erofs_superblock_corruption(FileImage& image) {
  constexpr std::size_t kSuperblock = 1024;
  constexpr std::uint32_t kSuperblockChecksumFeature = 1U;
  if ((image.u32(kSuperblock + 8) & kSuperblockChecksumFeature) == 0) {
    return fail("real EROFS fixture does not enable superblock checksum");
  }
  std::string error;
  if (!image.flip(kSuperblock + 256, error)) return fail(error);
  zerodroid::gsi::ErofsReader reader(image);
  const auto opened = reader.open();
  if (opened.valid ||
      opened.error.find("checksum mismatch") == std::string::npos) {
    return fail("EROFS accepted a corrupted checksum-covered superblock byte: " +
                opened.error);
  }
  return 0;
}

int test_ext4_inode_and_directory_corruption(FileImage& image) {
  constexpr std::size_t kSuperblock = 1024;
  constexpr std::uint32_t kMetadataChecksumFeature = 0x0400U;
  constexpr std::uint32_t kRootInode = 2U;
  const std::uint32_t log_block_size = image.u32(kSuperblock + 0x18);
  if (log_block_size > 6U) return fail("ext4 fixture block size is unsupported");
  const std::uint64_t block_size = 1024ULL << log_block_size;
  const std::uint32_t first_data_block = image.u32(kSuperblock + 0x14);
  const std::uint32_t inode_size = image.u16(kSuperblock + 0x58);
  if ((image.u32(kSuperblock + 0x64) & kMetadataChecksumFeature) == 0 ||
      inode_size < 128U) {
    return fail("real ext4 fixture does not enable metadata_csum");
  }

  const std::uint64_t descriptor_offset =
      static_cast<std::uint64_t>(first_data_block + 1U) * block_size;
  const std::uint64_t inode_table_block = image.u32(
      static_cast<std::size_t>(descriptor_offset) + 8U);
  const std::uint64_t root_inode_offset =
      inode_table_block * block_size +
      static_cast<std::uint64_t>(kRootInode - 1U) * inode_size;
  const std::uint64_t root_directory_block =
      image.u32(static_cast<std::size_t>(root_inode_offset) + 0x3CU);
  if (root_directory_block == 0) {
    return fail("ext4 fixture root inode has no first extent block");
  }

  {
    FileImage corrupted = image;
    std::string error;
    if (!corrupted.flip(root_inode_offset, error)) return fail(error);
    zerodroid::gsi::Ext4Reader reader(corrupted);
    const auto opened = reader.open();
    if (!opened.valid) return fail("ext4 inode-corruption fixture failed to open");
    zerodroid::gsi::Ext4Node node;
    if (reader.get_node(kRootInode, node, error) ||
        error.find("inode metadata checksum mismatch") == std::string::npos) {
      return fail("ext4 accepted a corrupted root inode: " + error);
    }
  }

  {
    FileImage corrupted = image;
    std::string error;
    const std::uint64_t directory_byte = root_directory_block * block_size + 8U;
    if (!corrupted.flip(directory_byte, error)) return fail(error);
    zerodroid::gsi::Ext4Reader reader(corrupted);
    if (!reader.open().valid) {
      return fail("ext4 directory-corruption fixture failed to open");
    }
    const auto directory = reader.read_directory(kRootInode);
    if (directory.success ||
        directory.error.find("directory metadata checksum mismatch") ==
            std::string::npos) {
      return fail("ext4 accepted a corrupted root directory block: " +
                  directory.error);
    }
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return fail("usage: filesystem_image_corruption_test <ext4|erofs> <image>");
  const std::string format(argv[1]);
  FileImage image(argv[2]);
  if (!image.error().empty()) return fail(image.error());
  if (format == "erofs") {
    if (test_erofs_superblock_corruption(image) != 0) return 1;
  } else if (format == "ext4") {
    if (test_ext4_inode_and_directory_corruption(image) != 0) return 1;
  } else {
    return fail("unsupported filesystem format: " + format);
  }
  std::cout << format << " real-image corruption rejection passed\n";
  return 0;
}
