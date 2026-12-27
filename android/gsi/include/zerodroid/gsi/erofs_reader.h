// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_image_analyzer.h"
#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

enum class ErofsNodeType {
  kRegular,
  kDirectory,
  kSymlink,
  kCharacterDevice,
  kBlockDevice,
  kFifo,
  kSocket,
  kUnknown,
};

struct ErofsNode {
  std::uint64_t nid = 0;
  std::uint64_t size = 0;
  std::uint64_t data_offset = 0;
  std::uint64_t inline_data_offset = 0;
  std::uint32_t start_block = 0;
  std::uint16_t mode = 0;
  std::uint16_t format = 0;
  std::uint16_t xattr_count = 0;
  std::uint8_t data_layout = 0;
  std::uint8_t inode_version = 0;
  ErofsNodeType type = ErofsNodeType::kUnknown;
};

struct ErofsDirectoryEntry {
  std::string name;
  std::uint64_t nid = 0;
  ErofsNodeType type = ErofsNodeType::kUnknown;
};

struct ErofsReaderLimits {
  std::uint64_t maximum_file_size = 16ULL * 1024ULL * 1024ULL;
  std::size_t maximum_directory_entries = 65536;
  std::size_t maximum_path_components = 256;
  std::size_t maximum_name_bytes = 255;
};

struct ErofsOpenResult {
  bool valid = false;
  std::uint32_t block_size = 0;
  std::uint32_t metadata_start_block = 0;
  std::uint64_t root_nid = 0;
  std::string volume_name;
  std::string error;
};

struct ErofsReadResult {
  bool success = false;
  std::vector<std::uint8_t> bytes;
  std::string error;
};

struct ErofsDirectoryResult {
  bool success = false;
  std::vector<ErofsDirectoryEntry> entries;
  std::string error;
};

class ErofsReader final {
 public:
  explicit ErofsReader(const GuestImageSource& source,
                       ErofsReaderLimits limits = {}) noexcept;

  [[nodiscard]] ErofsOpenResult open();
  [[nodiscard]] bool is_open() const noexcept { return opened_; }
  [[nodiscard]] const ErofsOpenResult& info() const noexcept { return info_; }

  [[nodiscard]] std::optional<ErofsNode> get_node(
      std::uint64_t nid, std::string& error) const;
  [[nodiscard]] ErofsDirectoryResult read_directory(
      std::uint64_t nid) const;
  [[nodiscard]] ErofsReadResult read_file(
      std::uint64_t nid, std::uint64_t offset,
      std::size_t maximum_bytes) const;
  [[nodiscard]] ErofsReadResult read_file(
      std::string_view absolute_path, std::size_t maximum_bytes) const;

 private:
  [[nodiscard]] ErofsReadResult read_node_data(
      const ErofsNode& node, std::uint64_t offset,
      std::size_t maximum_bytes) const;
  [[nodiscard]] std::optional<std::uint64_t> resolve_path(
      std::string_view absolute_path, std::string& error) const;

  const GuestImageSource& source_;
  ErofsReaderLimits limits_;
  ErofsOpenResult info_;
  std::uint64_t filesystem_size_ = 0;
  bool opened_ = false;
};

class ErofsMetadataSource final : public GsiMetadataSource {
 public:
  explicit ErofsMetadataSource(const ErofsReader& reader) noexcept
      : reader_(reader) {}

  [[nodiscard]] std::optional<std::string> read_text_file(
      std::string_view absolute_path, std::size_t maximum_bytes,
      std::string& error) const override;

 private:
  const ErofsReader& reader_;
};

}  // namespace zerodroid::gsi
