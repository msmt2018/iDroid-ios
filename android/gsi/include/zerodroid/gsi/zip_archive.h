// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace zerodroid::gsi {

class ZipRandomAccessSource {
 public:
  virtual ~ZipRandomAccessSource() = default;
  [[nodiscard]] virtual std::uint64_t size() const noexcept = 0;
  [[nodiscard]] virtual bool read_at(std::uint64_t offset,
                                     std::span<std::uint8_t> destination) const noexcept = 0;
};

class ZipOutputSink {
 public:
  virtual ~ZipOutputSink() = default;
  [[nodiscard]] virtual bool write(std::span<const std::uint8_t> bytes) = 0;
};

class ZipRawDeflateDecoder {
 public:
  virtual ~ZipRawDeflateDecoder() = default;
  [[nodiscard]] virtual bool decode(
      const ZipRandomAccessSource& source, std::uint64_t compressed_offset,
      std::uint64_t compressed_size, std::uint64_t expected_size,
      ZipOutputSink& output, std::string& error) const = 0;
};

struct ZipArchiveError {
  std::string message;
  std::uint64_t offset = 0;
};

struct ZipEntry {
  std::string name;
  std::uint16_t compression_method = 0;
  std::uint16_t flags = 0;
  std::uint32_t crc32 = 0;
  std::uint64_t compressed_size = 0;
  std::uint64_t uncompressed_size = 0;
  std::uint64_t local_header_offset = 0;
  std::uint32_t external_attributes = 0;
  bool is_directory = false;
};

struct ZipArchiveParseResult;

class ZipArchive final {
 public:
  static constexpr std::uint64_t kMaxCentralDirectoryBytes = 16ULL * 1024ULL * 1024ULL;
  static constexpr std::uint32_t kMaxEntries = 65535;
  static constexpr std::uint64_t kMaxSystemImageBytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;

  [[nodiscard]] static ZipArchiveParseResult open(
      std::shared_ptr<const ZipRandomAccessSource> source);

  [[nodiscard]] std::span<const ZipEntry> entries() const noexcept;
  [[nodiscard]] const ZipEntry* find_system_image() const noexcept;
  [[nodiscard]] const ZipEntry* find_partition_image(
      std::string_view partition_name) const noexcept;

  [[nodiscard]] bool extract_entry(
      const ZipEntry& entry, ZipOutputSink& output,
      const ZipRawDeflateDecoder* deflate_decoder,
      std::uint64_t maximum_output_bytes, std::string& error) const;

  [[nodiscard]] bool extract_system_image(
      ZipOutputSink& output, const ZipRawDeflateDecoder* deflate_decoder,
      std::uint64_t maximum_output_bytes, std::string& error) const;

 private:
  std::shared_ptr<const ZipRandomAccessSource> source_;
  std::vector<ZipEntry> entries_;
  std::optional<std::size_t> system_image_index_;

  friend struct ZipArchiveParseResult;
};

struct ZipArchiveParseResult {
  std::optional<ZipArchive> archive;
  std::optional<ZipArchiveError> error;

  [[nodiscard]] bool ok() const noexcept {
    return archive.has_value() && !error.has_value();
  }
};

}  // namespace zerodroid::gsi
