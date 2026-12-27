// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_analyzer.h"
#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

enum class Ext4NodeType {
  kRegular,
  kDirectory,
  kSymlink,
  kCharacterDevice,
  kBlockDevice,
  kFifo,
  kSocket,
  kUnknown,
};

struct Ext4Node {
  std::uint32_t inode = 0;
  std::uint64_t size = 0;
  std::uint16_t mode = 0;
  std::uint32_t flags = 0;
  Ext4NodeType type = Ext4NodeType::kUnknown;
};

struct Ext4DirectoryEntry {
  std::string name;
  std::uint32_t inode = 0;
  Ext4NodeType type = Ext4NodeType::kUnknown;
};

struct Ext4ReaderLimits {
  std::uint64_t maximum_file_size = 16ULL * 1024ULL * 1024ULL;
  std::size_t maximum_directory_entries = 65536;
  std::size_t maximum_path_components = 256;
  std::size_t maximum_name_bytes = 255;
  std::uint32_t maximum_extent_tree_depth = 5;
};

struct Ext4OpenResult {
  bool valid = false;
  std::uint32_t block_size = 0;
  std::uint32_t inode_size = 0;
  std::uint32_t descriptor_size = 0;
  std::uint32_t blocks_per_group = 0;
  std::uint32_t inodes_per_group = 0;
  std::uint64_t block_count = 0;
  std::uint32_t inode_count = 0;
  std::uint32_t group_count = 0;
  std::string volume_name;
  std::string error;
};

struct Ext4ReadResult {
  bool success = false;
  std::vector<std::uint8_t> bytes;
  std::string error;
};

struct Ext4DirectoryResult {
  bool success = false;
  std::vector<Ext4DirectoryEntry> entries;
  std::string error;
};

class Ext4Reader final {
 public:
  explicit Ext4Reader(const GuestImageSource& source,
                      Ext4ReaderLimits limits = {}) noexcept;

  [[nodiscard]] Ext4OpenResult open();
  [[nodiscard]] bool is_open() const noexcept { return opened_; }
  [[nodiscard]] const Ext4OpenResult& info() const noexcept { return info_; }
  [[nodiscard]] bool get_node(std::uint32_t inode, Ext4Node& node,
                              std::string& error) const;
  [[nodiscard]] Ext4DirectoryResult read_directory(
      std::uint32_t inode) const;
  [[nodiscard]] Ext4ReadResult read_file(
      std::uint32_t inode, std::uint64_t offset,
      std::size_t maximum_bytes) const;
  [[nodiscard]] Ext4ReadResult read_file(
      std::string_view absolute_path, std::size_t maximum_bytes) const;

 private:
  [[nodiscard]] bool read_inode(std::uint32_t inode,
                                std::vector<std::uint8_t>& raw,
                                std::string& error) const;
  [[nodiscard]] bool map_file_block(const std::uint8_t* inode_block,
                                    std::uint32_t inode_number,
                                    std::uint32_t logical_block,
                                    std::uint64_t& physical_block,
                                    std::uint32_t& run_length,
                                    bool& hole,
                                    std::string& error) const;
  [[nodiscard]] bool resolve_path(std::string_view path,
                                  std::uint32_t& inode,
                                  std::string& error) const;

  const GuestImageSource& source_;
  Ext4ReaderLimits limits_;
  Ext4OpenResult info_;
  std::uint32_t first_data_block_ = 0;
  std::uint32_t descriptor_table_block_ = 0;
  bool has_64bit_ = false;
  bool metadata_csum_ = false;
  std::uint32_t checksum_seed_ = 0;
  bool opened_ = false;
};

class Ext4MetadataSource final : public GsiMetadataSource {
 public:
  explicit Ext4MetadataSource(const Ext4Reader& reader) noexcept
      : reader_(reader) {}

  [[nodiscard]] std::optional<std::string> read_text_file(
      std::string_view absolute_path, std::size_t maximum_bytes,
      std::string& error) const override;

 private:
  const Ext4Reader& reader_;
};

}  // namespace zerodroid::gsi
