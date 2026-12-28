// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/zip_archive.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <set>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::uint32_t kEocdSignature = 0x06054b50U;
constexpr std::uint32_t kCentralSignature = 0x02014b50U;
constexpr std::uint32_t kLocalSignature = 0x04034b50U;
constexpr std::uint16_t kUtf8Flag = 1U << 11U;
constexpr std::uint16_t kEncryptedFlag = 1U;
constexpr std::uint16_t kStrongEncryptionFlag = 1U << 6U;
constexpr std::uint16_t kDataDescriptorFlag = 1U << 3U;
constexpr std::uint16_t kDeflateOptionFlags = (1U << 1U) | (1U << 2U);
constexpr std::size_t kEocdFixedSize = 22;
constexpr std::size_t kCentralFixedSize = 46;
constexpr std::size_t kLocalFixedSize = 30;
constexpr std::size_t kMaxNameBytes = 4096;
constexpr std::size_t kIoChunkBytes = 64U * 1024U;

std::uint16_t u16(const std::uint8_t* p) noexcept {
  return static_cast<std::uint16_t>(p[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8U);
}

std::uint32_t u32(const std::uint8_t* p) noexcept {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8U) |
         (static_cast<std::uint32_t>(p[2]) << 16U) |
         (static_cast<std::uint32_t>(p[3]) << 24U);
}

bool add_overflow(std::uint64_t a, std::uint64_t b,
                  std::uint64_t& result) noexcept {
  if (b > std::numeric_limits<std::uint64_t>::max() - a) {
    return true;
  }
  result = a + b;
  return false;
}

bool read_exact(const ZipRandomAccessSource& source, std::uint64_t offset,
                std::span<std::uint8_t> destination) noexcept {
  std::uint64_t end = 0;
  return !add_overflow(offset, destination.size(), end) &&
         end <= source.size() && source.read_at(offset, destination);
}

bool is_partition_image_name(std::string_view name) noexcept {
  return name == "system.img" || name == "vendor.img" ||
         name == "system_ext.img" || name == "product.img" ||
         name == "odm.img";
}

bool safe_archive_name(std::string_view name, bool& is_directory) noexcept {
  if (name.empty() || name.size() > kMaxNameBytes || name.front() == '/' ||
      name.find('\\') != std::string_view::npos ||
      name.find('\0') != std::string_view::npos ||
      name.find(':') != std::string_view::npos) {
    return false;
  }
  is_directory = name.back() == '/';
  std::size_t start = 0;
  while (start < name.size()) {
    const std::size_t end = name.find('/', start);
    const std::size_t length =
        (end == std::string_view::npos ? name.size() : end) - start;
    const std::string_view component = name.substr(start, length);
    if (component.empty()) {
      if (is_directory && start == name.size() - 1) {
        return true;
      }
      return false;
    }
    if (component == "." || component == "..") {
      return false;
    }
    if (end == std::string_view::npos) {
      return true;
    }
    start = end + 1;
  }
  return is_directory;
}

bool validate_extra_fields(std::span<const std::uint8_t> extra) noexcept {
  std::size_t cursor = 0;
  while (cursor < extra.size()) {
    if (extra.size() - cursor < 4) return false;
    const std::uint16_t identifier = u16(extra.data() + cursor);
    const std::uint16_t length = u16(extra.data() + cursor + 2);
    cursor += 4;
    if (length > extra.size() - cursor || identifier == 0x0001U) return false;
    cursor += length;
  }
  return true;
}

std::uint32_t crc32_update(std::uint32_t crc,
                           std::span<const std::uint8_t> bytes) noexcept {
  for (const std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return crc;
}

class CheckedCrcSink final : public ZipOutputSink {
 public:
  CheckedCrcSink(ZipOutputSink& target, std::uint64_t expected_size)
      : target_(target), expected_size_(expected_size) {}

  bool write(std::span<const std::uint8_t> bytes) override {
    if (bytes.size() > expected_size_ - written_) {
      error_ = "ZIP member expands beyond its declared size";
      return false;
    }
    if (!target_.write(bytes)) {
      error_ = "output sink rejected ZIP member data";
      return false;
    }
    crc_ = crc32_update(crc_, bytes);
    written_ += bytes.size();
    return true;
  }

  [[nodiscard]] bool finish(std::uint32_t expected_crc) {
    if (written_ != expected_size_) {
      error_ = "ZIP member size does not match its declaration";
      return false;
    }
    if ((crc_ ^ 0xffffffffU) != expected_crc) {
      error_ = "ZIP member CRC32 mismatch";
      return false;
    }
    return true;
  }

  [[nodiscard]] const std::string& error() const noexcept { return error_; }

 private:
  ZipOutputSink& target_;
  std::uint64_t expected_size_;
  std::uint64_t written_ = 0;
  std::uint32_t crc_ = 0xffffffffU;
  std::string error_;
};

}  // namespace

ZipArchiveParseResult ZipArchive::open(
    std::shared_ptr<const ZipRandomAccessSource> source) {
  if (!source || source->size() < kEocdFixedSize) {
    return {.error = ZipArchiveError{"ZIP source is null or too small", 0}};
  }

  const std::uint64_t source_size = source->size();
  const std::uint64_t search_size =
      std::min<std::uint64_t>(source_size, kEocdFixedSize + 65535ULL);
  const std::uint64_t search_offset = source_size - search_size;
  std::vector<std::uint8_t> tail(static_cast<std::size_t>(search_size));
  if (!read_exact(*source, search_offset, tail)) {
    return {.error = ZipArchiveError{"Unable to read ZIP end directory", search_offset}};
  }

  std::optional<std::size_t> eocd_position;
  for (std::size_t i = tail.size() - kEocdFixedSize + 1; i-- > 0;) {
    if (u32(tail.data() + i) != kEocdSignature) {
      continue;
    }
    const std::uint16_t comment_size = u16(tail.data() + i + 20);
    if (i + kEocdFixedSize + comment_size == tail.size()) {
      eocd_position = i;
      break;
    }
  }
  if (!eocd_position.has_value()) {
    return {.error = ZipArchiveError{"ZIP EOCD record not found", search_offset}};
  }

  const std::uint8_t* eocd = tail.data() + *eocd_position;
  const std::uint16_t disk_number = u16(eocd + 4);
  const std::uint16_t central_disk = u16(eocd + 6);
  const std::uint16_t entries_on_disk = u16(eocd + 8);
  const std::uint16_t total_entries = u16(eocd + 10);
  const std::uint32_t central_size = u32(eocd + 12);
  const std::uint32_t central_offset = u32(eocd + 16);
  if (disk_number != 0 || central_disk != 0 ||
      entries_on_disk != total_entries) {
    return {.error = ZipArchiveError{"Multi-disk ZIP archives are unsupported",
                                     search_offset + *eocd_position}};
  }
  if (total_entries == 0xffffU || central_size == 0xffffffffU ||
      central_offset == 0xffffffffU) {
    return {.error = ZipArchiveError{"ZIP64 archives are unsupported",
                                     search_offset + *eocd_position}};
  }
  if (total_entries > kMaxEntries || central_size > kMaxCentralDirectoryBytes) {
    return {.error = ZipArchiveError{"ZIP central directory exceeds safety limits",
                                     search_offset + *eocd_position}};
  }

  std::uint64_t central_end = 0;
  if (add_overflow(central_offset, central_size, central_end) ||
      central_end > search_offset + *eocd_position ||
      central_end > source_size) {
    return {.error = ZipArchiveError{"ZIP central directory bounds are invalid",
                                     central_offset}};
  }

  std::vector<std::uint8_t> central(central_size);
  if (!read_exact(*source, central_offset, central)) {
    return {.error = ZipArchiveError{"Unable to read ZIP central directory",
                                     central_offset}};
  }

  ZipArchive archive;
  archive.source_ = std::move(source);
  archive.entries_.reserve(total_entries);
  std::set<std::string> unique_names;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> local_ranges;
  local_ranges.reserve(total_entries);
  std::size_t cursor = 0;
  for (std::uint32_t index = 0; index < total_entries; ++index) {
    if (cursor > central.size() ||
        central.size() - cursor < kCentralFixedSize) {
      return {.error = ZipArchiveError{"Truncated ZIP central directory",
                                       central_offset + cursor}};
    }
    const std::uint8_t* record = central.data() + cursor;
    if (u32(record) != kCentralSignature) {
      return {.error = ZipArchiveError{"Invalid ZIP central directory signature",
                                       central_offset + cursor}};
    }

    const std::uint16_t flags = u16(record + 8);
    const std::uint16_t method = u16(record + 10);
    const std::uint32_t crc = u32(record + 16);
    const std::uint32_t compressed = u32(record + 20);
    const std::uint32_t uncompressed = u32(record + 24);
    const std::uint16_t name_size = u16(record + 28);
    const std::uint16_t extra_size = u16(record + 30);
    const std::uint16_t comment_size = u16(record + 32);
    const std::uint16_t start_disk = u16(record + 34);
    const std::uint32_t external_attributes = u32(record + 38);
    const std::uint32_t local_offset = u32(record + 42);
    const std::uint64_t record_size =
        static_cast<std::uint64_t>(kCentralFixedSize) + name_size +
        extra_size + comment_size;
    if (record_size > central.size() - cursor || name_size == 0 ||
        name_size > kMaxNameBytes) {
      return {.error = ZipArchiveError{"Invalid ZIP central entry lengths",
                                       central_offset + cursor}};
    }
    if (start_disk != 0 || compressed == 0xffffffffU ||
        uncompressed == 0xffffffffU || local_offset == 0xffffffffU) {
      return {.error = ZipArchiveError{"ZIP64 or split entry is unsupported",
                                       central_offset + cursor}};
    }
    if ((flags & (kEncryptedFlag | kStrongEncryptionFlag)) != 0) {
      return {.error = ZipArchiveError{"Encrypted ZIP entries are unsupported",
                                       central_offset + cursor}};
    }
    const std::uint16_t allowed_flags = kUtf8Flag | kDataDescriptorFlag |
      (method == 8 ? kDeflateOptionFlags : 0U);
    if ((flags & ~allowed_flags) != 0) {
      return {.error = ZipArchiveError{"Unsupported ZIP general-purpose flags",
                                       central_offset + cursor}};
    }
    if (method != 0 && method != 8) {
      return {.error = ZipArchiveError{"Unsupported ZIP compression method",
                                       central_offset + cursor}};
    }
    if (method == 0 && compressed != uncompressed) {
      return {.error = ZipArchiveError{"Stored ZIP entry has inconsistent sizes",
                                       central_offset + cursor}};
    }

    const std::span<const std::uint8_t> central_extra(
        record + kCentralFixedSize + name_size, extra_size);
    if (!validate_extra_fields(central_extra)) {
      return {.error = ZipArchiveError{"Malformed or ZIP64 central extra field",
                                       central_offset + cursor}};
    }

    std::string name(reinterpret_cast<const char*>(record + kCentralFixedSize),
                     name_size);
    if (!unique_names.insert(name).second) {
      return {.error = ZipArchiveError{"Duplicate ZIP member paths are forbidden",
                                       central_offset + cursor}};
    }
    bool is_directory = false;
    if (!safe_archive_name(name, is_directory)) {
      return {.error = ZipArchiveError{"Unsafe ZIP entry path",
                                       central_offset + cursor}};
    }
    const std::uint32_t unix_mode = external_attributes >> 16U;
    const std::uint32_t file_type = unix_mode & 0170000U;
    if (file_type == 0120000U) {
      return {.error = ZipArchiveError{"ZIP symbolic links are forbidden",
                                       central_offset + cursor}};
    }
    if (file_type != 0 && file_type != 0100000U && file_type != 0040000U) {
      return {.error = ZipArchiveError{"Unsupported ZIP entry file type",
                                       central_offset + cursor}};
    }
    if (is_directory && (compressed != 0 || uncompressed != 0)) {
      return {.error = ZipArchiveError{"ZIP directory entry contains data",
                                       central_offset + cursor}};
    }

    std::uint64_t local_fixed_end = 0;
    if (add_overflow(local_offset, kLocalFixedSize, local_fixed_end) ||
        local_fixed_end > central_offset) {
      return {.error = ZipArchiveError{"ZIP local header is out of bounds",
                                       local_offset}};
    }
    std::array<std::uint8_t, kLocalFixedSize> local{};
    if (!read_exact(*archive.source_, local_offset, local)) {
      return {.error = ZipArchiveError{"Unable to read ZIP local header",
                                       local_offset}};
    }
    if (u32(local.data()) != kLocalSignature ||
        u16(local.data() + 6) != flags ||
        u16(local.data() + 8) != method) {
      return {.error = ZipArchiveError{"ZIP local and central headers disagree",
                                       local_offset}};
    }
    const std::uint16_t local_name_size = u16(local.data() + 26);
    const std::uint16_t local_extra_size = u16(local.data() + 28);
    if (local_name_size != name_size) {
      return {.error = ZipArchiveError{"ZIP local filename length mismatch",
                                       local_offset}};
    }
    std::vector<std::uint8_t> local_name(local_name_size);
    if (!read_exact(*archive.source_, local_fixed_end, local_name) ||
        std::memcmp(local_name.data(), name.data(), name_size) != 0) {
      return {.error = ZipArchiveError{"ZIP local filename mismatch",
                                       local_fixed_end}};
    }
    std::vector<std::uint8_t> local_extra(local_extra_size);
    const std::uint64_t local_extra_offset = local_fixed_end + local_name_size;
    if (!read_exact(*archive.source_, local_extra_offset, local_extra) ||
        !validate_extra_fields(local_extra)) {
      return {.error = ZipArchiveError{"Malformed or ZIP64 local extra field",
                                       local_extra_offset}};
    }
    if ((flags & kDataDescriptorFlag) == 0 &&
        (u32(local.data() + 14) != crc ||
         u32(local.data() + 18) != compressed ||
         u32(local.data() + 22) != uncompressed)) {
      return {.error = ZipArchiveError{"ZIP local and central sizes or CRC disagree",
                                       local_offset}};
    }

    std::uint64_t data_offset = 0;
    if (add_overflow(local_fixed_end,
                     static_cast<std::uint64_t>(local_name_size) + local_extra_size,
                     data_offset)) {
      return {.error = ZipArchiveError{"ZIP data offset overflow", local_offset}};
    }
    std::uint64_t data_end = 0;
    if (add_overflow(data_offset, compressed, data_end) ||
        data_end > central_offset) {
      return {.error = ZipArchiveError{"ZIP member data overlaps directory or EOF",
                                       data_offset}};
    }

    std::uint64_t local_record_end = data_end;
    if ((flags & kDataDescriptorFlag) != 0) {
      std::array<std::uint8_t, 16> descriptor{};
      const std::uint64_t available = central_offset - data_end;
      const std::size_t descriptor_read =
          static_cast<std::size_t>(std::min<std::uint64_t>(available, descriptor.size()));
      if (descriptor_read < 12 ||
          !read_exact(*archive.source_, data_end,
                      std::span<std::uint8_t>(descriptor.data(), descriptor_read))) {
        return {.error = ZipArchiveError{"Truncated ZIP data descriptor", data_end}};
      }
      std::size_t descriptor_offset = 0;
      if (descriptor_read >= 16 && u32(descriptor.data()) == 0x08074b50U) {
        descriptor_offset = 4;
      }
      if (descriptor_read < descriptor_offset + 12 ||
          u32(descriptor.data() + descriptor_offset) != crc ||
          u32(descriptor.data() + descriptor_offset + 4) != compressed ||
          u32(descriptor.data() + descriptor_offset + 8) != uncompressed) {
        return {.error = ZipArchiveError{"ZIP data descriptor disagrees with central directory",
                                         data_end}};
      }
      local_record_end = data_end + descriptor_offset + 12;
    }
    local_ranges.emplace_back(local_offset, local_record_end);

    if (is_partition_image_name(name)) {
      if (is_directory || uncompressed == 0 ||
          uncompressed > kMaxSystemImageBytes) {
        return {.error = ZipArchiveError{"ZIP partition image size or type is invalid",
                                         central_offset + cursor}};
      }
      const bool duplicate_partition = std::any_of(
          archive.entries_.begin(), archive.entries_.end(),
          [&name](const ZipEntry& entry) { return entry.name == name; });
      if (duplicate_partition) {
        return {.error = ZipArchiveError{"Duplicate ZIP partition image entries are forbidden",
                                         central_offset + cursor}};
      }
      if (name == "system.img") {
        archive.system_image_index_ = archive.entries_.size();
      }
    }

    archive.entries_.push_back(ZipEntry{
        .name = std::move(name),
        .compression_method = method,
        .flags = flags,
        .crc32 = crc,
        .compressed_size = compressed,
        .uncompressed_size = uncompressed,
        .local_header_offset = local_offset,
        .external_attributes = external_attributes,
        .is_directory = is_directory,
    });
    cursor += static_cast<std::size_t>(record_size);
  }

  std::sort(local_ranges.begin(), local_ranges.end());
  for (std::size_t index = 1; index < local_ranges.size(); ++index) {
    if (local_ranges[index].first < local_ranges[index - 1].second) {
      return {.error = ZipArchiveError{"Overlapping ZIP local records are forbidden",
                                       local_ranges[index].first}};
    }
  }

  if (cursor != central.size()) {
    return {.error = ZipArchiveError{"Unexpected trailing central directory bytes",
                                     central_offset + cursor}};
  }
  if (!archive.system_image_index_.has_value()) {
    return {.error = ZipArchiveError{"ZIP archive does not contain system.img",
                                     central_offset}};
  }
  return {.archive = std::move(archive)};
}

std::span<const ZipEntry> ZipArchive::entries() const noexcept {
  return entries_;
}

const ZipEntry* ZipArchive::find_system_image() const noexcept {
  return find_partition_image("system");
}

const ZipEntry* ZipArchive::find_partition_image(
    std::string_view partition_name) const noexcept {
  if (partition_name != "system" && partition_name != "vendor" &&
      partition_name != "system_ext" && partition_name != "product" &&
      partition_name != "odm") {
    return nullptr;
  }
  const std::string expected = std::string(partition_name) + ".img";
  const auto found = std::find_if(
      entries_.begin(), entries_.end(),
      [&expected](const ZipEntry& entry) { return entry.name == expected; });
  return found == entries_.end() ? nullptr : &*found;
}

bool ZipArchive::extract_entry(
    const ZipEntry& entry, ZipOutputSink& output,
    const ZipRawDeflateDecoder* deflate_decoder,
    std::uint64_t maximum_output_bytes, std::string& error) const {
  const auto owned = std::find_if(
      entries_.begin(), entries_.end(),
      [&entry](const ZipEntry& candidate) {
        return candidate.local_header_offset == entry.local_header_offset &&
               candidate.name == entry.name;
      });
  if (owned == entries_.end()) {
    error = "ZIP entry is not a validated partition image from this archive";
    return false;
  }
  const ZipEntry& validated_entry = *owned;
  if (validated_entry.is_directory ||
      !is_partition_image_name(validated_entry.name)) {
    error = "ZIP entry is not a validated partition image from this archive";
    return false;
  }
  if (validated_entry.uncompressed_size > maximum_output_bytes) {
    error = "ZIP partition image exceeds configured extraction limit";
    return false;
  }

  std::array<std::uint8_t, kLocalFixedSize> local{};
  if (!read_exact(*source_, validated_entry.local_header_offset, local)) {
    error = "Unable to reread ZIP partition local header";
    return false;
  }
  const std::uint64_t data_offset =
      validated_entry.local_header_offset + kLocalFixedSize +
      u16(local.data() + 26) + u16(local.data() + 28);
  CheckedCrcSink checked_output(output, validated_entry.uncompressed_size);
  bool decoded = false;
  if (validated_entry.compression_method == 0) {
    std::vector<std::uint8_t> buffer(kIoChunkBytes);
    std::uint64_t consumed = 0;
    while (consumed < validated_entry.compressed_size) {
      const std::size_t count = static_cast<std::size_t>(
          std::min<std::uint64_t>(buffer.size(),
                                  validated_entry.compressed_size - consumed));
      if (!read_exact(*source_, data_offset + consumed,
                      std::span<std::uint8_t>(buffer.data(), count))) {
        error = "Unable to read stored ZIP partition image data";
        return false;
      }
      if (!checked_output.write(
              std::span<const std::uint8_t>(buffer.data(), count))) {
        error = checked_output.error();
        return false;
      }
      consumed += count;
    }
    decoded = true;
  } else if (validated_entry.compression_method == 8) {
    if (deflate_decoder == nullptr) {
      error = "DEFLATE ZIP partition image requires a raw-DEFLATE decoder";
      return false;
    }
    decoded = deflate_decoder->decode(*source_, data_offset,
                                      validated_entry.compressed_size,
                                      validated_entry.uncompressed_size,
                                      checked_output, error);
  } else {
    error = "Unsupported ZIP partition image compression method";
    return false;
  }
  if (!decoded) {
    if (error.empty()) {
      error = checked_output.error().empty()
                  ? "ZIP partition image decompression failed"
                  : checked_output.error();
    }
    return false;
  }
  if (!checked_output.finish(validated_entry.crc32)) {
    error = checked_output.error();
    return false;
  }
  return true;
}

bool ZipArchive::extract_system_image(
    ZipOutputSink& output, const ZipRawDeflateDecoder* deflate_decoder,
    std::uint64_t maximum_output_bytes, std::string& error) const {
  const ZipEntry* entry = find_system_image();
  if (entry == nullptr) {
    error = "system.img entry is unavailable";
    return false;
  }
  return extract_entry(*entry, output, deflate_decoder,
                       maximum_output_bytes, error);
}

}  // namespace zerodroid::gsi
