// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/erofs_reader.h"
#include "zerodroid/gsi/crc32c.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::uint64_t kSuperOffset = 1024;
constexpr std::uint32_t kMagic = 0xE0F5E1E2U;
constexpr std::size_t kCompactInodeSize = 32;
constexpr std::size_t kExtendedInodeSize = 64;
constexpr std::size_t kDirentSize = 12;
constexpr std::uint32_t kDirectoryMode = 0040000;
constexpr std::uint32_t kRegularMode = 0100000;
constexpr std::uint32_t kSymlinkMode = 0120000;
constexpr std::uint32_t kCharacterMode = 0020000;
constexpr std::uint32_t kBlockMode = 0060000;
constexpr std::uint32_t kFifoMode = 0010000;
constexpr std::uint32_t kSocketMode = 0140000;

std::uint16_t u16(const std::uint8_t* p, std::size_t o) noexcept {
  return static_cast<std::uint16_t>(p[o]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[o + 1]) << 8U);
}
std::uint32_t u32(const std::uint8_t* p, std::size_t o) noexcept {
  return static_cast<std::uint32_t>(p[o]) |
         (static_cast<std::uint32_t>(p[o + 1]) << 8U) |
         (static_cast<std::uint32_t>(p[o + 2]) << 16U) |
         (static_cast<std::uint32_t>(p[o + 3]) << 24U);
}
std::uint64_t u64(const std::uint8_t* p, std::size_t o) noexcept {
  return static_cast<std::uint64_t>(u32(p, o)) |
         (static_cast<std::uint64_t>(u32(p, o + 4)) << 32U);
}
bool range_ok(std::uint64_t offset, std::uint64_t length,
              std::uint64_t total) noexcept {
  return offset <= total && length <= total - offset;
}
ErofsNodeType node_type(std::uint16_t mode) noexcept {
  switch (mode & 0170000U) {
    case kRegularMode: return ErofsNodeType::kRegular;
    case kDirectoryMode: return ErofsNodeType::kDirectory;
    case kSymlinkMode: return ErofsNodeType::kSymlink;
    case kCharacterMode: return ErofsNodeType::kCharacterDevice;
    case kBlockMode: return ErofsNodeType::kBlockDevice;
    case kFifoMode: return ErofsNodeType::kFifo;
    case kSocketMode: return ErofsNodeType::kSocket;
    default: return ErofsNodeType::kUnknown;
  }
}
ErofsReadResult read_failure(std::string message) {
  ErofsReadResult result;
  result.error = std::move(message);
  return result;
}
ErofsDirectoryResult directory_failure(std::string message) {
  ErofsDirectoryResult result;
  result.error = std::move(message);
  return result;
}

}  // namespace

ErofsReader::ErofsReader(const GuestImageSource& source,
                         ErofsReaderLimits limits) noexcept
    : source_(source), limits_(limits) {}

ErofsOpenResult ErofsReader::open() {
  opened_ = false;
  info_ = {};
  filesystem_size_ = 0;
  if (limits_.maximum_file_size == 0 ||
      limits_.maximum_directory_entries == 0 ||
      limits_.maximum_path_components == 0 ||
      limits_.maximum_name_bytes == 0) {
    info_.error = "EROFS reader limits must be non-zero";
    return info_;
  }
  if (!range_ok(kSuperOffset, 128, source_.size())) {
    info_.error = "Image is too small for the EROFS superblock";
    return info_;
  }
  std::array<std::uint8_t, 128> sb{};
  if (!source_.read_at(kSuperOffset, sb.data(), sb.size(), info_.error)) {
    if (info_.error.empty()) info_.error = "Unable to read EROFS superblock";
    return info_;
  }
  if (u32(sb.data(), 0) != kMagic) {
    info_.error = "EROFS magic does not match";
    return info_;
  }
  const std::uint8_t block_bits = sb[12];
  if (block_bits < 9 || block_bits > 16) {
    info_.error = "EROFS block-size exponent is unsupported";
    return info_;
  }
  if (sb[0x0D] != 0) {
    info_.error = "EROFS superblock extension slots are not supported";
    return info_;
  }
  const std::uint32_t incompat = u32(sb.data(), 0x50);
  if (incompat != 0) {
    info_.error = "EROFS incompatible feature flags are not supported";
    return info_;
  }
  if (u16(sb.data(), 0x54) != 0) {
    info_.error = "Compressed EROFS superblock images are not supported";
    return info_;
  }
  if (sb[0x5A] != 0) {
    info_.error = "Non-core EROFS directory block sizes are not supported";
    return info_;
  }
  const std::uint32_t block_size = 1U << block_bits;
  const std::uint32_t compatible = u32(sb.data(), 0x08);
  constexpr std::uint32_t kFeatureCompatSuperblockChecksum = 0x00000001U;
  if ((compatible & kFeatureCompatSuperblockChecksum) != 0) {
    std::size_t checksum_length = block_size;
    if (checksum_length > kSuperOffset) {
      checksum_length -= kSuperOffset;
    }
    if (checksum_length < 8U) {
      info_.error = "EROFS superblock checksum range is too small";
      return info_;
    }
    checksum_length -= 8U;
    std::vector<std::uint8_t> checksum_data(checksum_length);
    if (!source_.read_at(kSuperOffset + 8U, checksum_data.data(),
                         checksum_data.size(), info_.error)) {
      if (info_.error.empty()) {
        info_.error = "Unable to read EROFS superblock checksum range";
      }
      return info_;
    }
    const std::uint32_t expected = u32(sb.data(), 4);
    const std::uint32_t actual =
        crc32c(0x5045B54AU, checksum_data.data(), checksum_data.size());
    if (actual != expected) {
      info_.error = "EROFS superblock CRC32C checksum mismatch";
      return info_;
    }
  }
  const std::uint32_t blocks = u32(sb.data(), 0x24);
  const std::uint32_t meta_block = u32(sb.data(), 0x28);
  const std::uint64_t root_nid = u16(sb.data(), 0x0E);
  if (blocks == 0 || meta_block >= blocks) {
    info_.error = "EROFS superblock has invalid block or root inode metadata";
    return info_;
  }
  const std::uint64_t filesystem_size =
      static_cast<std::uint64_t>(blocks) * block_size;
  if (filesystem_size > source_.size()) {
    info_.error = "EROFS declared block range exceeds the image";
    return info_;
  }
  filesystem_size_ = filesystem_size;
  info_.block_size = block_size;
  info_.metadata_start_block = meta_block;
  info_.root_nid = root_nid;
  std::size_t label_size = 16;
  while (label_size > 0 && sb[0x40 + label_size - 1] == 0) --label_size;
  info_.volume_name.assign(
      reinterpret_cast<const char*>(sb.data() + 0x40), label_size);
  info_.valid = true;
  opened_ = true;
  return info_;
}

std::optional<ErofsNode> ErofsReader::get_node(
    std::uint64_t nid, std::string& error) const {
  if (!opened_) {
    error = "EROFS reader is not open";
    return std::nullopt;
  }
  if (nid > (std::numeric_limits<std::uint64_t>::max() -
             static_cast<std::uint64_t>(info_.metadata_start_block) *
                 info_.block_size) / kCompactInodeSize) {
    error = "EROFS inode offset overflows";
    return std::nullopt;
  }
  const std::uint64_t inode_offset =
      static_cast<std::uint64_t>(info_.metadata_start_block) *
          info_.block_size + nid * kCompactInodeSize;
  if (!range_ok(inode_offset, kCompactInodeSize, filesystem_size_)) {
    error = "EROFS inode metadata is outside the image";
    return std::nullopt;
  }
  std::array<std::uint8_t, kExtendedInodeSize> raw{};
  if (!source_.read_at(inode_offset, raw.data(), kCompactInodeSize, error)) {
    if (error.empty()) error = "Unable to read EROFS inode";
    return std::nullopt;
  }
  const std::uint16_t format = u16(raw.data(), 0);
  if ((format & 0xFFE0U) != 0) {
    error = "EROFS inode uses unsupported format flags";
    return std::nullopt;
  }
  const std::uint8_t version = static_cast<std::uint8_t>(format & 1U);
  const std::uint8_t layout = static_cast<std::uint8_t>((format >> 1U) & 7U);
  if (layout != 0 && layout != 2) {
    error = "EROFS inode data layout is unsupported (only flat plain/inline are supported)";
    return std::nullopt;
  }
  const std::size_t inode_size =
      version == 0 ? kCompactInodeSize : kExtendedInodeSize;
  if (!range_ok(inode_offset, inode_size, filesystem_size_)) {
    error = "EROFS extended inode metadata is outside the image";
    return std::nullopt;
  }
  if (version != 0 &&
      !source_.read_at(inode_offset, raw.data(), inode_size, error)) {
    if (error.empty()) error = "Unable to read extended EROFS inode";
    return std::nullopt;
  }
  const std::uint16_t xattr_count = u16(raw.data(), 2);
  const std::uint16_t mode = u16(raw.data(), 4);
  const std::uint64_t size =
      version == 0 ? u32(raw.data(), 8) : u64(raw.data(), 8);
  const std::uint32_t start_block = u32(raw.data(), 16);
  if (size > limits_.maximum_file_size) {
    error = "EROFS inode exceeds configured file-size limit";
    return std::nullopt;
  }
  const std::uint64_t xattr_bytes =
      xattr_count == 0 ? 0 : 12ULL + 4ULL * (xattr_count - 1U);
  const std::uint64_t metadata_end = inode_offset + inode_size + xattr_bytes;
  if (!range_ok(inode_offset + inode_size, xattr_bytes, filesystem_size_)) {
    error = "EROFS inline xattr area exceeds the image";
    return std::nullopt;
  }
  ErofsNode node;
  node.nid = nid;
  node.size = size;
  node.mode = mode;
  node.format = format;
  node.xattr_count = xattr_count;
  node.data_layout = layout;
  node.inode_version = version;
  node.type = node_type(mode);
  node.start_block = start_block;
  if (layout == 0) {
    const std::uint64_t data_offset =
        static_cast<std::uint64_t>(start_block) * info_.block_size;
    const std::uint64_t data_length =
        size / info_.block_size + (size % info_.block_size == 0 ? 0 : 1);
    if (data_length > std::numeric_limits<std::uint64_t>::max() /
                          info_.block_size ||
        !range_ok(data_offset, data_length * info_.block_size,
                  filesystem_size_)) {
      error = "EROFS flat file data extends beyond the filesystem";
      return std::nullopt;
    }
    node.data_offset = data_offset;
  } else {
    const std::uint64_t tail = size % info_.block_size;
    const std::uint64_t inline_offset = metadata_end;
    const std::uint64_t inline_block_offset = inline_offset % info_.block_size;
    if (tail != 0 &&
        (inline_block_offset + tail > info_.block_size ||
         !range_ok(inline_offset, tail, filesystem_size_))) {
      error = "EROFS inline tail crosses its metadata block or filesystem boundary";
      return std::nullopt;
    }
    const std::uint64_t head_size = size - tail;
    const std::uint64_t data_offset =
        static_cast<std::uint64_t>(start_block) * info_.block_size;
    if (head_size != 0 &&
        !range_ok(data_offset, head_size, filesystem_size_)) {
      error = "EROFS inline inode head data extends beyond the filesystem";
      return std::nullopt;
    }
    node.data_offset = data_offset;
    node.inline_data_offset = inline_offset;
  }
  return node;
}

ErofsReadResult ErofsReader::read_node_data(
    const ErofsNode& node, std::uint64_t offset,
    std::size_t maximum_bytes) const {
  if (node.type != ErofsNodeType::kRegular &&
      node.type != ErofsNodeType::kDirectory) {
    return read_failure("EROFS node is not a regular file or directory");
  }
  if (offset > node.size) return read_failure("EROFS read offset exceeds file size");
  const std::uint64_t available = node.size - offset;
  const std::uint64_t count64 =
      std::min<std::uint64_t>(available, maximum_bytes);
  if (count64 > limits_.maximum_file_size ||
      count64 > std::numeric_limits<std::size_t>::max()) {
    return read_failure("EROFS read exceeds configured limit");
  }
  ErofsReadResult result;
  result.bytes.resize(static_cast<std::size_t>(count64));
  if (result.bytes.empty()) {
    result.success = true;
    return result;
  }
  const std::uint64_t tail_size =
      node.data_layout == 2 ? node.size % info_.block_size : 0;
  const std::uint64_t head_size = node.size - tail_size;
  std::size_t completed = 0;
  while (completed < result.bytes.size()) {
    const std::uint64_t logical = offset + completed;
    std::uint64_t physical = 0;
    std::uint64_t segment = 0;
    if (logical < head_size) {
      physical = node.data_offset + logical;
      segment = std::min<std::uint64_t>(
          head_size - logical, result.bytes.size() - completed);
    } else {
      if (node.data_layout != 2) {
        return read_failure("EROFS data mapping is inconsistent");
      }
      physical = node.inline_data_offset + (logical - head_size);
      segment = result.bytes.size() - completed;
    }
    if (!range_ok(physical, segment, filesystem_size_)) {
      return read_failure("EROFS data read exceeds image bounds");
    }
    std::string error;
    if (!source_.read_at(physical, result.bytes.data() + completed,
                         static_cast<std::size_t>(segment), error)) {
      return read_failure(error.empty() ? "EROFS data read failed"
                                        : std::move(error));
    }
    completed += static_cast<std::size_t>(segment);
  }
  result.success = true;
  return result;
}

ErofsReadResult ErofsReader::read_file(
    std::uint64_t nid, std::uint64_t offset,
    std::size_t maximum_bytes) const {
  std::string error;
  const auto node = get_node(nid, error);
  if (!node.has_value()) return read_failure(std::move(error));
  return read_node_data(*node, offset, maximum_bytes);
}

ErofsDirectoryResult ErofsReader::read_directory(std::uint64_t nid) const {
  std::string error;
  const auto directory = get_node(nid, error);
  if (!directory.has_value()) return directory_failure(std::move(error));
  if (directory->type != ErofsNodeType::kDirectory) {
    return directory_failure("EROFS inode is not a directory");
  }
  if (directory->size > limits_.maximum_file_size) {
    return directory_failure("EROFS directory exceeds configured size limit");
  }
  const auto bytes = read_node_data(*directory, 0,
                                    static_cast<std::size_t>(directory->size));
  if (!bytes.success) return directory_failure(bytes.error);
  ErofsDirectoryResult result;
  const std::size_t block_size = info_.block_size;
  for (std::size_t block_offset = 0; block_offset < bytes.bytes.size();
       block_offset += block_size) {
    const std::size_t block_length =
        std::min(block_size, bytes.bytes.size() - block_offset);
    if (block_length < kDirentSize) continue;
    const std::uint8_t* block = bytes.bytes.data() + block_offset;
    const std::uint16_t first_name_offset = u16(block, 8);
    if (first_name_offset == 0 || first_name_offset % kDirentSize != 0) {
      return directory_failure("EROFS directory has invalid first name offset");
    }
    const std::size_t entry_count = first_name_offset / kDirentSize;
    if (entry_count == 0 ||
        entry_count > limits_.maximum_directory_entries ||
        entry_count > block_length / kDirentSize) {
      return directory_failure("EROFS directory entry count is invalid");
    }
    std::uint16_t previous_name_offset = 0;
    for (std::size_t i = 0; i < entry_count; ++i) {
      const std::size_t entry_offset = i * kDirentSize;
      const std::uint64_t child_nid = u64(block, entry_offset);
      const std::uint16_t name_offset = u16(block, entry_offset + 8);
      const std::uint8_t file_type = block[entry_offset + 10];
      if (block[entry_offset + 11] != 0 ||
          name_offset < entry_count * kDirentSize ||
          name_offset >= block_length ||
          (i != 0 && name_offset <= previous_name_offset)) {
        return directory_failure("EROFS directory entry metadata is malformed");
      }
      previous_name_offset = name_offset;
      std::size_t name_end = block_length;
      if (i + 1 < entry_count) {
        name_end = u16(block, (i + 1) * kDirentSize + 8);
      } else {
        const auto* begin = block + name_offset;
        const auto* end = block + block_length;
        const auto* nul = std::find(begin, end, 0);
        name_end = static_cast<std::size_t>(nul - block);
      }
      if (name_end <= name_offset ||
          name_end - name_offset > limits_.maximum_name_bytes) {
        return directory_failure("EROFS directory filename length is invalid");
      }
      const std::string name(
          reinterpret_cast<const char*>(block + name_offset),
          name_end - name_offset);
      if (name.find('/') != std::string::npos ||
          name.find('\0') != std::string::npos ||
          name == "." || name == "..") {
        if (name == "." || name == "..") continue;
        return directory_failure("EROFS directory contains an unsafe filename");
      }
      ErofsNodeType type = ErofsNodeType::kUnknown;
      switch (file_type) {
        case 1: type = ErofsNodeType::kRegular; break;
        case 2: type = ErofsNodeType::kDirectory; break;
        case 3: type = ErofsNodeType::kCharacterDevice; break;
        case 4: type = ErofsNodeType::kBlockDevice; break;
        case 5: type = ErofsNodeType::kFifo; break;
        case 6: type = ErofsNodeType::kSocket; break;
        case 7: type = ErofsNodeType::kSymlink; break;
        case 0: break;
        default:
          return directory_failure("EROFS directory has an unknown file type");
      }
      result.entries.push_back({name, child_nid, type});
      if (result.entries.size() > limits_.maximum_directory_entries) {
        return directory_failure("EROFS directory exceeds entry-count limit");
      }
    }
  }
  result.success = true;
  return result;
}

std::optional<std::uint64_t> ErofsReader::resolve_path(
    std::string_view path, std::string& error) const {
  if (path.empty() || path.front() != '/') {
    error = "EROFS paths must be absolute";
    return std::nullopt;
  }
  std::uint64_t current = info_.root_nid;
  std::size_t cursor = 1;
  std::size_t components = 0;
  while (cursor < path.size()) {
    while (cursor < path.size() && path[cursor] == '/') ++cursor;
    if (cursor == path.size()) break;
    const std::size_t end = path.find('/', cursor);
    const std::string_view component = path.substr(
        cursor, end == std::string_view::npos ? path.size() - cursor
                                               : end - cursor);
    if (component == "." || component == ".." ||
        component.find('\0') != std::string_view::npos ||
        component.size() > limits_.maximum_name_bytes) {
      error = "EROFS path contains an invalid component";
      return std::nullopt;
    }
    if (++components > limits_.maximum_path_components) {
      error = "EROFS path exceeds component-count limit";
      return std::nullopt;
    }
    std::string node_error;
    const auto node = get_node(current, node_error);
    if (!node.has_value()) {
      error = std::move(node_error);
      return std::nullopt;
    }
    if (node->type != ErofsNodeType::kDirectory) {
      error = "EROFS path component parent is not a directory";
      return std::nullopt;
    }
    const auto directory = read_directory(current);
    if (!directory.success) {
      error = directory.error;
      return std::nullopt;
    }
    const auto found = std::find_if(
        directory.entries.begin(), directory.entries.end(),
        [component](const ErofsDirectoryEntry& entry) {
          return entry.name == component;
        });
    if (found == directory.entries.end()) {
      error = "EROFS path component was not found: " + std::string(component);
      return std::nullopt;
    }
    current = found->nid;
    if (end == std::string_view::npos) break;
    cursor = end + 1;
  }
  return current;
}

ErofsReadResult ErofsReader::read_file(
    std::string_view path, std::size_t maximum_bytes) const {
  std::string error;
  const auto nid = resolve_path(path, error);
  if (!nid.has_value()) return read_failure(std::move(error));
  return read_file(*nid, 0, maximum_bytes);
}

std::optional<std::string> ErofsMetadataSource::read_text_file(
    std::string_view path, std::size_t maximum_bytes,
    std::string& error) const {
  const auto result = reader_.read_file(path, maximum_bytes);
  if (!result.success) {
    error = result.error;
    return std::nullopt;
  }
  if (result.bytes.empty()) return std::string{};
  return std::string(reinterpret_cast<const char*>(result.bytes.data()),
                     result.bytes.size());
}

}  // namespace zerodroid::gsi
