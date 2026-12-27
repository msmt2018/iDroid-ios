// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/ext4_reader.h"
#include "zerodroid/gsi/crc32c.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::uint64_t kSuperblockOffset = 1024;
constexpr std::size_t kSuperblockSize = 1024;
constexpr std::uint16_t kExt4Magic = 0xEF53;
constexpr std::uint32_t kIncompatFiletype = 0x0002;
constexpr std::uint32_t kIncompatRecover = 0x0004;
constexpr std::uint32_t kIncompatMetaBg = 0x0010;
constexpr std::uint32_t kIncompatExtents = 0x0040;
constexpr std::uint32_t kIncompat64Bit = 0x0080;
constexpr std::uint32_t kIncompatMmp = 0x0100;
constexpr std::uint32_t kIncompatFlexBg = 0x0200;
constexpr std::uint32_t kIncompatCsumSeed = 0x2000;
constexpr std::uint32_t kIncompatEaInode = 0x0400;
constexpr std::uint32_t kIncompatInlineData = 0x8000;
constexpr std::uint32_t kIncompatEncrypt = 0x10000;
constexpr std::uint32_t kIncompatCasefold = 0x20000;
constexpr std::uint32_t kSupportedIncompat =
    kIncompatFiletype | kIncompatExtents | kIncompat64Bit | kIncompatFlexBg |
    kIncompatCsumSeed;
constexpr std::uint32_t kRoCompatSparseSuper = 0x0001;
constexpr std::uint32_t kRoCompatLargeFile = 0x0002;
constexpr std::uint32_t kRoCompatBtreeDir = 0x0004;
constexpr std::uint32_t kRoCompatHugeFile = 0x0008;
constexpr std::uint32_t kRoCompatDirNlink = 0x0020;
constexpr std::uint32_t kRoCompatExtraIsize = 0x0040;
constexpr std::uint32_t kRoCompatGdtCsum = 0x0010;
constexpr std::uint32_t kRoCompatBigalloc = 0x0200;
constexpr std::uint32_t kRoCompatMetadataCsum = 0x0400;
constexpr std::uint32_t kRoCompatVerity = 0x0800;
constexpr std::uint32_t kRoCompatOrphanPresent = 0x1000;
constexpr std::uint32_t kCreatorOsLinux = 0;
constexpr std::uint8_t kCsumTypeCrc32c = 1;
constexpr std::uint32_t kSupportedRoCompat =
    kRoCompatSparseSuper | kRoCompatLargeFile | kRoCompatBtreeDir |
    kRoCompatHugeFile | kRoCompatDirNlink | kRoCompatExtraIsize;
constexpr std::uint32_t kInodeFlagExtents = 0x00080000;
constexpr std::uint32_t kInodeFlagIndex = 0x00001000;
constexpr std::uint16_t kExtentMagic = 0xF30A;
constexpr std::size_t kExtentHeaderSize = 12;
constexpr std::size_t kExtentRecordSize = 12;
constexpr std::uint32_t kRootInode = 2;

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

std::uint32_t crc32c_u32(std::uint32_t crc, std::uint32_t value) noexcept {
  std::array<std::uint8_t, 4> bytes{
      static_cast<std::uint8_t>(value),
      static_cast<std::uint8_t>(value >> 8U),
      static_cast<std::uint8_t>(value >> 16U),
      static_cast<std::uint8_t>(value >> 24U)};
  return crc32c(crc, bytes.data(), bytes.size());
}

bool range_ok(std::uint64_t offset, std::uint64_t length,
              std::uint64_t total) noexcept {
  return offset <= total && length <= total - offset;
}

bool add_overflow(std::uint64_t left, std::uint64_t right,
                  std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) return true;
  result = left + right;
  return false;
}

Ext4NodeType node_type(std::uint16_t mode) noexcept {
  switch (mode & 0170000U) {
    case 0100000U: return Ext4NodeType::kRegular;
    case 0040000U: return Ext4NodeType::kDirectory;
    case 0120000U: return Ext4NodeType::kSymlink;
    case 0020000U: return Ext4NodeType::kCharacterDevice;
    case 0060000U: return Ext4NodeType::kBlockDevice;
    case 0010000U: return Ext4NodeType::kFifo;
    case 0140000U: return Ext4NodeType::kSocket;
    default: return Ext4NodeType::kUnknown;
  }
}

Ext4NodeType directory_type(std::uint8_t type) noexcept {
  switch (type) {
    case 1: return Ext4NodeType::kRegular;
    case 2: return Ext4NodeType::kDirectory;
    case 3: return Ext4NodeType::kCharacterDevice;
    case 4: return Ext4NodeType::kBlockDevice;
    case 5: return Ext4NodeType::kFifo;
    case 6: return Ext4NodeType::kSocket;
    case 7: return Ext4NodeType::kSymlink;
    default: return Ext4NodeType::kUnknown;
  }
}

bool verify_dx_checksum(const std::uint8_t* block, std::size_t block_size,
                         std::uint32_t inode_seed, bool root,
                         std::string& error) noexcept {
  const std::size_t count_offset = root ? 32U : 8U;
  if (block_size < count_offset + 4U + 8U) {
    error = "ext4 htree index block is too small";
    return false;
  }
  if (root) {
    if (u32(block, 0) == 0 || u16(block, 4) != 12 ||
        u32(block, 12) == 0 || u16(block, 16) != block_size - 12U ||
        u32(block, 24) != 0 || block[28] != 1U || block[29] != 8U ||
        block[30] != 0 || block[31] != 0) {
      error = "ext4 htree root header is malformed";
      return false;
    }
  } else if (u32(block, 0) != 0 || u16(block, 4) != block_size ||
             block[6] != 0 || block[7] != 0) {
    error = "ext4 htree interior node header is malformed";
    return false;
  }
  const std::uint16_t limit = u16(block, count_offset);
  const std::uint16_t count = u16(block, count_offset + 2U);
  const std::size_t available =
      (block_size - sizeof(std::uint32_t) * 2U - count_offset) / 8U;
  if (limit == 0 || limit > available || count == 0 || count > limit) {
    error = "ext4 htree count/limit fields are invalid";
    return false;
  }
  const std::size_t tail_offset = count_offset +
                                 static_cast<std::size_t>(limit) * 8U;
  if (!range_ok(tail_offset, 8U, block_size) ||
      u32(block, tail_offset) != 0) {
    error = "ext4 htree checksum tail is malformed";
    return false;
  }
  const std::uint32_t expected = u32(block, tail_offset + 4U);
  std::uint32_t actual = crc32c(
      inode_seed, block, count_offset + static_cast<std::size_t>(count) * 8U);
  actual = crc32c(actual, block + tail_offset, sizeof(std::uint32_t));
  constexpr std::uint32_t zero_checksum = 0;
  actual = crc32c_u32(actual, zero_checksum);
  if (actual != expected) {
    error = "ext4 htree index metadata checksum mismatch";
    return false;
  }
  return true;
}

std::string read_label(const std::uint8_t* data, std::size_t offset,
                       std::size_t length) {
  std::size_t end = 0;
  while (end < length && data[offset + end] != 0) ++end;
  return std::string(reinterpret_cast<const char*>(data + offset), end);
}

Ext4ReadResult read_failure(std::string message) {
  Ext4ReadResult result;
  result.error = std::move(message);
  return result;
}

Ext4DirectoryResult directory_failure(std::string message) {
  Ext4DirectoryResult result;
  result.error = std::move(message);
  return result;
}

}  // namespace

Ext4Reader::Ext4Reader(const GuestImageSource& source,
                       Ext4ReaderLimits limits) noexcept
    : source_(source), limits_(limits) {}

Ext4OpenResult Ext4Reader::open() {
  opened_ = false;
  metadata_csum_ = false;
  checksum_seed_ = 0;
  info_ = {};
  if (limits_.maximum_file_size == 0 ||
      limits_.maximum_directory_entries == 0 ||
      limits_.maximum_path_components == 0 ||
      limits_.maximum_name_bytes == 0 ||
      limits_.maximum_extent_tree_depth == 0 ||
      limits_.maximum_extent_tree_depth > 5) {
    info_.error = "ext4 reader limits are invalid";
    return info_;
  }
  if (!range_ok(kSuperblockOffset, kSuperblockSize, source_.size())) {
    info_.error = "Image is too small to contain an ext4 superblock";
    return info_;
  }

  std::array<std::uint8_t, kSuperblockSize> sb{};
  if (!source_.read_at(kSuperblockOffset, sb.data(), sb.size(), info_.error)) {
    if (info_.error.empty()) info_.error = "Unable to read ext4 superblock";
    return info_;
  }
  if (u16(sb.data(), 0x38) != kExt4Magic) {
    info_.error = "ext4 superblock magic does not match";
    return info_;
  }

  const std::uint32_t log_block_size = u32(sb.data(), 0x18);
  if (log_block_size > 6) {
    info_.error = "ext4 block size exponent is unsupported";
    return info_;
  }
  const std::uint32_t block_size = 1024U << log_block_size;
  const std::uint32_t log_cluster_size = u32(sb.data(), 0x1C);
  if (log_cluster_size != log_block_size) {
    info_.error = "ext4 bigalloc or non-standard cluster sizing is unsupported";
    return info_;
  }

  const std::uint32_t incompat = u32(sb.data(), 0x60);
  const std::uint32_t ro_compat = u32(sb.data(), 0x64);
  const bool metadata_csum = (ro_compat & kRoCompatMetadataCsum) != 0;
  if ((incompat & kIncompatCsumSeed) != 0 && !metadata_csum) {
    info_.error = "ext4 checksum-seed feature requires metadata_csum";
    return info_;
  }
  if (metadata_csum) {
    if (sb[0x175] != kCsumTypeCrc32c) {
      info_.error = "ext4 metadata checksum algorithm is unsupported";
      return info_;
    }
    const std::uint32_t expected = u32(sb.data(), 0x3FC);
    const std::uint32_t actual =
        crc32c(0xFFFFFFFFU, sb.data(), 0x3FC);
    if (actual != expected) {
      info_.error = "ext4 superblock metadata checksum mismatch";
      return info_;
    }
    if (u32(sb.data(), 0x48) != kCreatorOsLinux) {
      info_.error = "ext4 metadata checksum creator OS is unsupported";
      return info_;
    }
    checksum_seed_ = (incompat & kIncompatCsumSeed) != 0
                         ? u32(sb.data(), 0x270)
                         : crc32c(0xFFFFFFFFU, sb.data() + 0x68, 16);
  } else {
    checksum_seed_ = 0;
  }
  metadata_csum_ = metadata_csum;
  if ((incompat & kIncompatRecover) != 0) {
    info_.error = "ext4 journal recovery is required; refusing raw metadata reads";
    return info_;
  }
  if ((incompat & kIncompatMetaBg) != 0 ||
      (incompat & kIncompatMmp) != 0 ||
      (incompat & kIncompatEaInode) != 0 ||
      (incompat & kIncompatInlineData) != 0 ||
      (incompat & kIncompatEncrypt) != 0 ||
      (incompat & kIncompatCasefold) != 0 ||
      (incompat & ~kSupportedIncompat) != 0) {
    info_.error = "ext4 image uses unsupported incompatible feature flags";
    return info_;
  }
  if ((incompat & kIncompatExtents) == 0) {
    info_.error = "ext4 image does not advertise extent-based block mapping";
    return info_;
  }
  if ((incompat & kIncompatFiletype) == 0) {
    info_.error = "ext4 directory file-type encoding is not enabled";
    return info_;
  }

  if ((ro_compat & (kRoCompatGdtCsum | kRoCompatBigalloc |
                   kRoCompatVerity | kRoCompatOrphanPresent)) != 0 ||
      (ro_compat & ~(kSupportedRoCompat | kRoCompatMetadataCsum)) != 0) {
    info_.error = "ext4 image uses unsupported read-only-compatible features";
    return info_;
  }
  const std::uint16_t filesystem_state = u16(sb.data(), 0x3A);
  if ((filesystem_state & 0x0001U) == 0 ||
      (filesystem_state & 0x0002U) != 0) {
    info_.error = "ext4 filesystem is not marked clean";
    return info_;
  }

  const std::uint32_t block_count_low = u32(sb.data(), 0x04);
  has_64bit_ = (incompat & kIncompat64Bit) != 0;
  const std::uint64_t block_count =
      static_cast<std::uint64_t>(block_count_low) |
      (has_64bit_ ? static_cast<std::uint64_t>(u32(sb.data(), 0x150)) << 32U
                  : 0ULL);
  const std::uint32_t inode_count = u32(sb.data(), 0x00);
  const std::uint32_t blocks_per_group = u32(sb.data(), 0x20);
  const std::uint32_t inodes_per_group = u32(sb.data(), 0x28);
  const std::uint32_t first_data_block = u32(sb.data(), 0x14);
  const std::uint32_t inode_size = u16(sb.data(), 0x58);
  const std::uint32_t descriptor_size =
      has_64bit_ ? u16(sb.data(), 0xFE) : 32U;

  if (block_count == 0 || inode_count < kRootInode ||
      blocks_per_group == 0 || inodes_per_group == 0 ||
      first_data_block != (block_size == 1024U ? 1U : 0U) ||
      inode_size < 128 ||
      inode_size > block_size || (inode_size & (inode_size - 1U)) != 0 ||
      descriptor_size < (has_64bit_ ? 64U : 32U) ||
      descriptor_size > block_size || (descriptor_size % 8U) != 0) {
    info_.error = "ext4 superblock contains invalid geometry";
    return info_;
  }
  if (block_count > std::numeric_limits<std::uint64_t>::max() / block_size ||
      block_count * block_size > source_.size()) {
    info_.error = "ext4 declared block range exceeds the image";
    return info_;
  }
  if (first_data_block >= block_count) {
    info_.error = "ext4 first data block is outside the filesystem";
    return info_;
  }

  const std::uint64_t data_blocks = block_count - first_data_block;
  const std::uint64_t groups =
      data_blocks / blocks_per_group +
      (data_blocks % blocks_per_group == 0 ? 0ULL : 1ULL);
  const std::uint64_t inode_groups =
      static_cast<std::uint64_t>(inode_count) / inodes_per_group +
      (inode_count % inodes_per_group == 0 ? 0ULL : 1ULL);
  if (groups == 0 || groups > std::numeric_limits<std::uint32_t>::max() ||
      inode_groups > groups) {
    info_.error = "ext4 block or inode group count is invalid";
    return info_;
  }
  const std::uint64_t descriptor_offset =
      static_cast<std::uint64_t>(first_data_block + 1U) * block_size;
  const std::uint64_t descriptor_bytes = groups * descriptor_size;
  if (!range_ok(descriptor_offset, descriptor_bytes, source_.size())) {
    info_.error = "ext4 group descriptor table exceeds the image";
    return info_;
  }

  first_data_block_ = first_data_block;
  descriptor_table_block_ = first_data_block + 1U;
  info_.block_size = block_size;
  info_.inode_size = inode_size;
  info_.descriptor_size = descriptor_size;
  info_.blocks_per_group = blocks_per_group;
  info_.inodes_per_group = inodes_per_group;
  info_.block_count = block_count;
  info_.inode_count = inode_count;
  info_.group_count = static_cast<std::uint32_t>(groups);
  info_.volume_name = read_label(sb.data(), 0x78, 16);
  info_.valid = true;
  opened_ = true;
  return info_;
}

bool Ext4Reader::read_inode(std::uint32_t inode,
                            std::vector<std::uint8_t>& raw,
                            std::string& error) const {
  if (!opened_) {
    error = "ext4 reader is not open";
    return false;
  }
  if (inode == 0 || inode > info_.inode_count) {
    error = "ext4 inode number is outside the inode table";
    return false;
  }
  const std::uint32_t zero_based = inode - 1U;
  const std::uint32_t group = zero_based / info_.inodes_per_group;
  const std::uint32_t index = zero_based % info_.inodes_per_group;
  if (group >= info_.group_count) {
    error = "ext4 inode group is outside the descriptor table";
    return false;
  }

  const std::uint64_t descriptor_offset =
      static_cast<std::uint64_t>(descriptor_table_block_) * info_.block_size +
      static_cast<std::uint64_t>(group) * info_.descriptor_size;
  std::vector<std::uint8_t> descriptor(info_.descriptor_size, 0);
  if (!source_.read_at(descriptor_offset, descriptor.data(),
                       descriptor.size(), error)) {
    if (error.empty()) error = "Unable to read ext4 group descriptor";
    return false;
  }
  if (metadata_csum_) {
    const std::uint16_t stored = u16(descriptor.data(), 0x1E);
    std::vector<std::uint8_t> checksum_bytes = descriptor;
    checksum_bytes[0x1E] = 0;
    checksum_bytes[0x1F] = 0;
    std::uint32_t checksum = crc32c_u32(checksum_seed_, group);
    checksum = crc32c(checksum, checksum_bytes.data(),
                      checksum_bytes.size());
    if (static_cast<std::uint16_t>(checksum) != stored) {
      error = "ext4 group descriptor metadata checksum mismatch";
      return false;
    }
  }
  std::uint64_t inode_table_block = u32(descriptor.data(), 8);
  if (has_64bit_) {
    inode_table_block |= static_cast<std::uint64_t>(
                             u32(descriptor.data(), 40))
                         << 32U;
  }
  if (inode_table_block >= info_.block_count ||
      inode_table_block >
          std::numeric_limits<std::uint64_t>::max() / info_.block_size) {
    error = "ext4 inode table block address is invalid";
    return false;
  }
  const std::uint64_t table_offset = inode_table_block * info_.block_size;
  const std::uint64_t inode_delta =
      static_cast<std::uint64_t>(index) * info_.inode_size;
  std::uint64_t inode_offset = 0;
  if (add_overflow(table_offset, inode_delta, inode_offset) ||
      !range_ok(inode_offset, info_.inode_size, source_.size())) {
    error = "ext4 inode record is outside the image";
    return false;
  }
  raw.assign(info_.inode_size, 0);
  if (!source_.read_at(inode_offset, raw.data(), raw.size(), error)) {
    if (error.empty()) error = "Unable to read ext4 inode record";
    return false;
  }
  if (metadata_csum_) {
    if (raw.size() < 128) {
      error = "ext4 inode is too small for metadata checksum fields";
      return false;
    }
    const std::uint16_t stored_low = u16(raw.data(), 0x7C);
    const std::uint16_t extra_isize =
        raw.size() >= 130 ? u16(raw.data(), 0x80) : 0;
    const bool has_high = raw.size() >= 132 && extra_isize >= 4;
    const std::uint16_t stored_high =
        has_high ? u16(raw.data(), 0x82) : 0;
    std::vector<std::uint8_t> checksum_bytes = raw;
    checksum_bytes[0x7C] = 0;
    checksum_bytes[0x7D] = 0;
    if (has_high) {
      checksum_bytes[0x82] = 0;
      checksum_bytes[0x83] = 0;
    }
    std::uint32_t checksum = crc32c_u32(checksum_seed_, inode);
    checksum = crc32c_u32(checksum, u32(raw.data(), 0x64));
    checksum = crc32c(checksum, checksum_bytes.data(),
                      checksum_bytes.size());
    const std::uint32_t stored =
        static_cast<std::uint32_t>(stored_low) |
        (static_cast<std::uint32_t>(stored_high) << 16U);
    if ((has_high ? checksum : (checksum & 0xFFFFU)) != stored) {
      error = "ext4 inode metadata checksum mismatch";
      return false;
    }
  }
  return true;
}

bool Ext4Reader::get_node(std::uint32_t inode, Ext4Node& node,
                          std::string& error) const {
  std::vector<std::uint8_t> raw;
  if (!read_inode(inode, raw, error)) return false;
  node = {};
  node.inode = inode;
  node.mode = u16(raw.data(), 0);
  node.type = node_type(node.mode);
  node.size = u32(raw.data(), 4);
  if (node.type == Ext4NodeType::kRegular) {
    node.size |= static_cast<std::uint64_t>(u32(raw.data(), 0x6C)) << 32U;
  }
  node.flags = u32(raw.data(), 0x20);
  if (node.size > limits_.maximum_file_size) {
    error = "ext4 inode exceeds configured file-size limit";
    return false;
  }
  if (node.type == Ext4NodeType::kRegular ||
      node.type == Ext4NodeType::kDirectory) {
    if ((node.flags & kInodeFlagExtents) == 0) {
      error = "ext4 inode does not use extent-based block mapping";
      return false;
    }
  }
  return true;
}

bool Ext4Reader::map_file_block(const std::uint8_t* inode_block,
                                std::uint32_t inode_number,
                                std::uint32_t logical_block,
                                std::uint64_t& physical_block,
                                std::uint32_t& run_length, bool& hole,
                                std::string& error) const {
  std::array<std::uint8_t, 60> root{};
  std::memcpy(root.data(), inode_block, root.size());
  const std::uint8_t* current = root.data();
  std::vector<std::uint8_t> external;
  std::uint32_t expected_depth = std::numeric_limits<std::uint32_t>::max();

  for (std::uint32_t level = 0; level <= limits_.maximum_extent_tree_depth;
       ++level) {
    const std::uint16_t magic = u16(current, 0);
    const std::uint16_t entries = u16(current, 2);
    const std::uint16_t maximum = u16(current, 4);
    const std::uint16_t depth = u16(current, 6);
    const std::size_t capacity =
        (level == 0 ? root.size() : info_.block_size -
             (metadata_csum_ ? sizeof(std::uint32_t) : 0U)) -
        kExtentHeaderSize;
    if (magic != kExtentMagic || depth > limits_.maximum_extent_tree_depth ||
        (expected_depth != std::numeric_limits<std::uint32_t>::max() &&
         depth + 1U != expected_depth) ||
        maximum > capacity / kExtentRecordSize || entries > maximum) {
      error = "ext4 extent tree header is malformed";
      return false;
    }
    if (depth == 0) {
      std::uint32_t previous_end = 0;
      bool found = false;
      for (std::uint16_t i = 0; i < entries; ++i) {
        const std::size_t offset = kExtentHeaderSize +
                                   static_cast<std::size_t>(i) *
                                       kExtentRecordSize;
        const std::uint32_t logical = u32(current, offset);
        const std::uint16_t encoded_length = u16(current, offset + 4);
        const std::uint32_t length =
            encoded_length > 0x8000U
                ? static_cast<std::uint32_t>(encoded_length - 0x8000U)
                : encoded_length;
        const std::uint64_t physical =
            static_cast<std::uint64_t>(u32(current, offset + 8)) |
            (static_cast<std::uint64_t>(u16(current, offset + 6)) << 32U);
        if (length == 0 || (i != 0 && logical < previous_end) ||
            physical >= info_.block_count ||
            length > info_.block_count - physical) {
          error = "ext4 extent record has invalid logical or physical bounds";
          return false;
        }
        previous_end = logical + length;
        if (logical_block >= logical && logical_block - logical < length) {
          const std::uint32_t delta = logical_block - logical;
          physical_block = physical + delta;
          run_length = length - delta;
          hole = encoded_length > 0x8000U;
          found = true;
          break;
        }
      }
      if (!found) {
        physical_block = 0;
        run_length = 1;
        hole = true;
      }
      return true;
    }

    if (entries == 0) {
      physical_block = 0;
      run_length = 1;
      hole = true;
      return true;
    }
    std::uint64_t child_block = 0;
    std::uint32_t selected_logical = 0;
    bool selected = false;
    for (std::uint16_t i = 0; i < entries; ++i) {
      const std::size_t offset = kExtentHeaderSize +
                                 static_cast<std::size_t>(i) *
                                     kExtentRecordSize;
      const std::uint32_t logical = u32(current, offset);
      const std::uint64_t block =
          static_cast<std::uint64_t>(u32(current, offset + 4)) |
          (static_cast<std::uint64_t>(u16(current, offset + 8)) << 32U);
      if (block == 0 || block >= info_.block_count ||
          (i != 0 && logical < selected_logical)) {
        error = "ext4 extent index record is invalid";
        return false;
      }
      if (logical <= logical_block) {
        selected = true;
        selected_logical = logical;
        child_block = block;
      } else {
        break;
      }
    }
    if (!selected) {
      physical_block = 0;
      run_length = 1;
      hole = true;
      return true;
    }
    external.assign(info_.block_size, 0);
    const std::uint64_t child_offset = child_block * info_.block_size;
    if (!source_.read_at(child_offset, external.data(), external.size(),
                         error)) {
      if (error.empty()) error = "Unable to read ext4 extent index block";
      return false;
    }
    if (metadata_csum_) {
      const std::uint32_t generation = u32(inode_block, 0x3CU);
      std::uint32_t inode_seed = crc32c_u32(checksum_seed_, inode_number);
      inode_seed = crc32c_u32(inode_seed, generation);
      const std::uint16_t extent_maximum = u16(external.data(), 4);
      const std::size_t checksum_offset =
          kExtentHeaderSize +
          static_cast<std::size_t>(extent_maximum) * kExtentRecordSize;
      if (extent_maximum == 0 ||
          !range_ok(checksum_offset, sizeof(std::uint32_t),
                    info_.block_size)) {
        error = "ext4 extent-tree checksum tail is outside its block";
        return false;
      }
      const std::uint32_t expected = u32(external.data(), checksum_offset);
      const std::uint32_t actual =
          crc32c(inode_seed, external.data(), checksum_offset);
      if (actual != expected) {
        error = "ext4 extent-tree block metadata checksum mismatch";
        return false;
      }
    }
    current = external.data();
    expected_depth = depth;
  }

  error = "ext4 extent tree exceeds configured traversal depth";
  return false;
}

Ext4ReadResult Ext4Reader::read_file(std::uint32_t inode,
                                     std::uint64_t offset,
                                     std::size_t maximum_bytes) const {
  Ext4Node node;
  std::string error;
  if (!get_node(inode, node, error)) return read_failure(std::move(error));
  if (node.type != Ext4NodeType::kRegular &&
      node.type != Ext4NodeType::kDirectory) {
    return read_failure("ext4 inode is not a regular file or directory");
  }
  if (offset > node.size) return read_failure("ext4 read offset exceeds file size");
  const std::uint64_t count64 =
      std::min<std::uint64_t>(node.size - offset, maximum_bytes);
  if (count64 > limits_.maximum_file_size ||
      count64 > std::numeric_limits<std::size_t>::max()) {
    return read_failure("ext4 read exceeds configured byte limit");
  }
  std::vector<std::uint8_t> raw;
  if (!read_inode(inode, raw, error)) return read_failure(std::move(error));

  Ext4ReadResult result;
  result.bytes.resize(static_cast<std::size_t>(count64));
  std::size_t completed = 0;
  while (completed < result.bytes.size()) {
    const std::uint64_t logical_offset = offset + completed;
    const std::uint32_t logical_block =
        static_cast<std::uint32_t>(logical_offset / info_.block_size);
    const std::size_t within_block =
        static_cast<std::size_t>(logical_offset % info_.block_size);
    std::uint64_t physical_block = 0;
    std::uint32_t run_length = 0;
    bool hole = false;
    if (!map_file_block(raw.data() + 0x28, inode, logical_block, physical_block,
                        run_length, hole, error)) {
      return read_failure(std::move(error));
    }
    const std::size_t segment = std::min(
        result.bytes.size() - completed,
        static_cast<std::size_t>(info_.block_size) - within_block);
    if (hole) {
      std::fill_n(result.bytes.data() + completed, segment, 0);
    } else {
      const std::uint64_t physical_offset =
          physical_block * info_.block_size + within_block;
      if (!range_ok(physical_offset, segment, source_.size()) ||
          !source_.read_at(physical_offset, result.bytes.data() + completed,
                           segment, error)) {
        if (error.empty()) error = "ext4 file data extends beyond the image";
        return read_failure(std::move(error));
      }
    }
    completed += segment;
  }
  result.success = true;
  return result;
}

Ext4DirectoryResult Ext4Reader::read_directory(std::uint32_t inode) const {
  Ext4Node node;
  std::string error;
  if (!get_node(inode, node, error)) return directory_failure(std::move(error));
  if (node.type != Ext4NodeType::kDirectory) {
    return directory_failure("ext4 inode is not a directory");
  }
  std::vector<std::uint8_t> raw_inode;
  if (!read_inode(inode, raw_inode, error)) {
    return directory_failure(std::move(error));
  }
  const bool indexed_directory = (node.flags & kInodeFlagIndex) != 0;
  // Indexed directories are enumerated by scanning every logical directory
  // block. Htree root/interior blocks contain zero-inode fake dirents and are
  // skipped by the ordinary dirent walker; leaf blocks contain normal entries.
  const auto data = read_file(inode, 0, static_cast<std::size_t>(node.size));
  if (!data.success) return directory_failure(data.error);

  std::uint32_t inode_checksum_seed = 0;
  if (metadata_csum_) {
    inode_checksum_seed = crc32c_u32(checksum_seed_, inode);
    inode_checksum_seed =
        crc32c_u32(inode_checksum_seed, u32(raw_inode.data(), 0x64));
  }

  Ext4DirectoryResult result;
  std::size_t cursor = 0;
  while (cursor < data.bytes.size()) {
    const std::size_t block_start = cursor;
    const std::size_t block_length =
        std::min<std::size_t>(info_.block_size, data.bytes.size() - cursor);
    const bool htree_index_block =
        indexed_directory &&
        (cursor == 0 ||
         (block_length >= 8 && u32(data.bytes.data() + block_start, 0) == 0 &&
          u16(data.bytes.data() + block_start, 4) == info_.block_size));
    if (metadata_csum_) {
      if (block_length != info_.block_size) {
        return directory_failure("ext4 checksummed directory block is truncated");
      }
      if (htree_index_block) {
        if (!verify_dx_checksum(data.bytes.data() + block_start,
                                info_.block_size, inode_checksum_seed,
                                cursor == 0, error)) {
          return directory_failure(std::move(error));
        }
      } else {
        if (block_length < 12) {
          return directory_failure("ext4 checksummed directory block is too small");
        }
        const std::size_t tail = block_start + info_.block_size - 12;
        const std::uint8_t* tail_data = data.bytes.data() + tail;
        if (u32(tail_data, 0) != 0 || u16(tail_data, 4) != 12 ||
            tail_data[6] != 0 || tail_data[7] != 0xDE) {
          return directory_failure("ext4 directory checksum tail is malformed");
        }
        const std::uint32_t expected = u32(tail_data, 8);
        const std::uint32_t actual =
            crc32c(inode_checksum_seed, data.bytes.data() + block_start,
                   info_.block_size - 12);
        if (actual != expected) {
          return directory_failure("ext4 directory metadata checksum mismatch");
        }
      }
    }
    const std::size_t parse_end =
        block_start + block_length - (metadata_csum_ ? 12U : 0U);
    if (htree_index_block) {
      cursor = block_start + block_length;
      continue;
    }
    while (cursor < parse_end) {
    const std::size_t block_remaining = parse_end - cursor;
    if (block_remaining < 8) {
      cursor += block_remaining;
      continue;
    }
    const std::uint8_t* entry = data.bytes.data() + cursor;
    const std::uint32_t child_inode = u32(entry, 0);
    const std::uint16_t encoded_record_length = u16(entry, 4);
    const std::uint32_t record_length =
        encoded_record_length == 0 && info_.block_size == 65536U
            ? 65536U
            : encoded_record_length;
    const std::uint8_t name_length = entry[6];
    const std::uint8_t file_type = entry[7];
    if (record_length < 8 || (record_length & 3U) != 0 ||
        record_length > block_remaining ||
        record_length > data.bytes.size() - cursor ||
        name_length > record_length - 8U ||
        name_length > limits_.maximum_name_bytes) {
      return directory_failure("ext4 directory entry has invalid bounds");
    }
    if (child_inode != 0 && name_length != 0) {
      std::string name(reinterpret_cast<const char*>(entry + 8), name_length);
      if (name.find('/') != std::string::npos ||
          name.find('\0') != std::string::npos) {
        return directory_failure("ext4 directory entry contains an invalid name");
      }
      result.entries.push_back(
          Ext4DirectoryEntry{name, child_inode, directory_type(file_type)});
      if (result.entries.size() > limits_.maximum_directory_entries) {
        return directory_failure("ext4 directory exceeds configured entry limit");
      }
    }
    cursor += record_length;
    }
    cursor = block_start + block_length;
  }
  result.success = true;
  return result;
}

bool Ext4Reader::resolve_path(std::string_view path, std::uint32_t& inode,
                              std::string& error) const {
  if (path.empty() || path.front() != '/') {
    error = "ext4 path must be absolute";
    return false;
  }
  inode = kRootInode;
  std::size_t cursor = 1;
  std::size_t components = 0;
  while (cursor < path.size()) {
    const std::size_t slash = path.find('/', cursor);
    const std::size_t end =
        slash == std::string_view::npos ? path.size() : slash;
    const std::string_view component = path.substr(cursor, end - cursor);
    if (component.empty()) {
      cursor = end + 1;
      continue;
    }
    if (component == "." || component == ".." ||
        component.size() > limits_.maximum_name_bytes) {
      error = "ext4 path contains an unsupported component";
      return false;
    }
    if (++components > limits_.maximum_path_components) {
      error = "ext4 path exceeds configured component limit";
      return false;
    }
    const auto directory = read_directory(inode);
    if (!directory.success) {
      error = directory.error;
      return false;
    }
    bool found = false;
    for (const auto& entry : directory.entries) {
      if (entry.name == component) {
        inode = entry.inode;
        found = true;
        break;
      }
    }
    if (!found) {
      error = "ext4 path component was not found: " + std::string(component);
      return false;
    }
    if (slash == std::string_view::npos) break;
    cursor = slash + 1;
  }
  return true;
}

Ext4ReadResult Ext4Reader::read_file(std::string_view absolute_path,
                                     std::size_t maximum_bytes) const {
  std::uint32_t inode = 0;
  std::string error;
  if (!resolve_path(absolute_path, inode, error)) {
    return read_failure(std::move(error));
  }
  return read_file(inode, 0, maximum_bytes);
}

std::optional<std::string> Ext4MetadataSource::read_text_file(
    std::string_view absolute_path, std::size_t maximum_bytes,
    std::string& error) const {
  if (maximum_bytes == std::numeric_limits<std::size_t>::max()) {
    error = "ext4 metadata read limit is invalid";
    return std::nullopt;
  }
  const auto result = reader_.read_file(absolute_path, maximum_bytes + 1U);
  if (!result.success) {
    error = result.error;
    return std::nullopt;
  }
  if (result.bytes.size() > maximum_bytes) {
    error = "ext4 metadata file exceeds configured read limit";
    return std::nullopt;
  }
  if (result.bytes.empty()) return std::string{};
  return std::string(reinterpret_cast<const char*>(result.bytes.data()),
                     result.bytes.size());
}

}  // namespace zerodroid::gsi
