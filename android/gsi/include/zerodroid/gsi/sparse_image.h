// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace zerodroid::gsi {

enum class SparseChunkType : std::uint16_t {
  kRaw = 0xcac1,
  kFill = 0xcac2,
  kDontCare = 0xcac3,
  kCrc32 = 0xcac4,
};

struct SparseImageError {
  std::string message;
  std::size_t offset = 0;
};

struct SparseImageChunk {
  SparseChunkType type = SparseChunkType::kRaw;
  std::uint32_t output_blocks = 0;
  std::uint64_t logical_offset = 0;
  std::uint64_t logical_size = 0;
  std::size_t payload_offset = 0;
  std::uint32_t fill_word = 0;
};

struct SparseImageParseResult;

class SparseImage final {
 public:
  static constexpr std::uint32_t kMagic = 0xed26ff3aU;
  static constexpr std::uint16_t kMajorVersion = 1;
  static constexpr std::uint16_t kMinorVersion = 0;

  [[nodiscard]] static SparseImageParseResult parse(
      std::span<const std::uint8_t> bytes);

  [[nodiscard]] std::uint64_t logical_size() const noexcept;
  [[nodiscard]] std::uint32_t block_size() const noexcept;
  [[nodiscard]] std::uint32_t block_count() const noexcept;
  [[nodiscard]] std::uint32_t image_checksum() const noexcept;
  [[nodiscard]] std::span<const SparseImageChunk> chunks() const noexcept;

  // Reads the expanded image without materializing it. DONT_CARE chunks read as zeroes.
  [[nodiscard]] bool read(std::uint64_t offset,
                          std::span<std::uint8_t> destination) const noexcept;

 private:
  std::span<const std::uint8_t> source_;
  std::vector<SparseImageChunk> chunks_;
  std::uint32_t block_size_ = 0;
  std::uint32_t block_count_ = 0;
  std::uint32_t image_checksum_ = 0;
  std::uint64_t logical_size_ = 0;

  friend struct SparseImageParseResult;
};

struct SparseImageParseResult {
  std::optional<SparseImage> image;
  std::optional<SparseImageError> error;

  [[nodiscard]] bool ok() const noexcept {
    return image.has_value() && !error.has_value();
  }
};

}  // namespace zerodroid::gsi
