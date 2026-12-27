// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/sparse_image.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::size_t kFileHeaderMinSize = 28;
constexpr std::size_t kChunkHeaderMinSize = 12;
constexpr std::uint16_t kRaw = static_cast<std::uint16_t>(SparseChunkType::kRaw);
constexpr std::uint16_t kFill = static_cast<std::uint16_t>(SparseChunkType::kFill);
constexpr std::uint16_t kDontCare =
    static_cast<std::uint16_t>(SparseChunkType::kDontCare);
constexpr std::uint16_t kCrc32 =
    static_cast<std::uint16_t>(SparseChunkType::kCrc32);

std::uint16_t read_u16(std::span<const std::uint8_t> bytes,
                       std::size_t offset) noexcept {
  return static_cast<std::uint16_t>(bytes[offset]) |
         static_cast<std::uint16_t>(
             static_cast<std::uint16_t>(bytes[offset + 1]) << 8U);
}

std::uint32_t read_u32(std::span<const std::uint8_t> bytes,
                       std::size_t offset) noexcept {
  return static_cast<std::uint32_t>(bytes[offset]) |
         (static_cast<std::uint32_t>(bytes[offset + 1]) << 8U) |
         (static_cast<std::uint32_t>(bytes[offset + 2]) << 16U) |
         (static_cast<std::uint32_t>(bytes[offset + 3]) << 24U);
}

bool add_overflow(std::uint64_t left, std::uint64_t right,
                  std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) return true;
  result = left + right;
  return false;
}

bool multiply_overflow(std::uint64_t left, std::uint64_t right,
                       std::uint64_t& result) noexcept {
  if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left)
    return true;
  result = left * right;
  return false;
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

std::uint32_t crc32_zeros(std::uint32_t crc, std::uint64_t count) noexcept {
  constexpr std::array<std::uint8_t, 4096> zeros{};
  while (count != 0) {
    const std::size_t step = static_cast<std::size_t>(
        std::min<std::uint64_t>(count, zeros.size()));
    crc = crc32_update(crc, std::span<const std::uint8_t>(zeros.data(), step));
    count -= step;
  }
  return crc;
}

std::uint32_t crc32_fill(std::uint32_t crc, std::uint32_t word,
                         std::uint64_t count) noexcept {
  const std::array<std::uint8_t, 4> pattern{
      static_cast<std::uint8_t>(word),
      static_cast<std::uint8_t>(word >> 8U),
      static_cast<std::uint8_t>(word >> 16U),
      static_cast<std::uint8_t>(word >> 24U)};
  while (count >= pattern.size()) {
    crc = crc32_update(crc, pattern);
    count -= pattern.size();
  }
  if (count != 0) {
    crc = crc32_update(
        crc, std::span<const std::uint8_t>(pattern.data(),
                                           static_cast<std::size_t>(count)));
  }
  return crc;
}

SparseImageParseResult failure(std::string message, std::size_t offset) {
  SparseImageParseResult result;
  result.error = SparseImageError{std::move(message), offset};
  return result;
}

}  // namespace

SparseImageParseResult SparseImage::parse(
    std::span<const std::uint8_t> bytes) {
  if (bytes.size() < kFileHeaderMinSize)
    return failure("sparse image is shorter than its file header", bytes.size());

  if (read_u32(bytes, 0) != kMagic)
    return failure("invalid Android sparse image magic", 0);

  const std::uint16_t major = read_u16(bytes, 4);
  const std::uint16_t minor = read_u16(bytes, 6);
  const std::uint16_t file_header_size = read_u16(bytes, 8);
  const std::uint16_t chunk_header_size = read_u16(bytes, 10);
  const std::uint32_t block_size = read_u32(bytes, 12);
  const std::uint32_t total_blocks = read_u32(bytes, 16);
  const std::uint32_t total_chunks = read_u32(bytes, 20);
  const std::uint32_t image_checksum = read_u32(bytes, 24);

  if (major != kMajorVersion || minor > kMinorVersion)
    return failure("unsupported Android sparse image version", 4);
  if (file_header_size < kFileHeaderMinSize ||
      file_header_size > bytes.size())
    return failure("invalid sparse file header size", 8);
  if (chunk_header_size < kChunkHeaderMinSize)
    return failure("invalid sparse chunk header size", 10);
  if (block_size < 4 || (block_size & (block_size - 1U)) != 0 ||
      (block_size % 4U) != 0)
    return failure("sparse block size must be a power of two and 4-byte aligned",
                   12);
  if (total_blocks == 0 || total_chunks == 0)
    return failure("sparse image must contain at least one output block and chunk",
                   16);

  std::uint64_t logical_size = 0;
  if (multiply_overflow(total_blocks, block_size, logical_size))
    return failure("sparse logical image size overflows uint64", 16);

  const std::size_t available_chunk_headers =
      (bytes.size() - file_header_size) / chunk_header_size;
  if (total_chunks > available_chunk_headers)
    return failure("declared sparse chunk count cannot fit in the input image",
                   20);

  SparseImage image;
  image.source_ = bytes;
  image.block_size_ = block_size;
  image.block_count_ = total_blocks;
  image.image_checksum_ = image_checksum;
  image.logical_size_ = logical_size;
  image.chunks_.reserve(total_chunks);

  std::size_t cursor = file_header_size;
  std::uint64_t output_blocks = 0;
  std::uint32_t crc = 0xffffffffU;

  for (std::uint32_t index = 0; index < total_chunks; ++index) {
    if (cursor > bytes.size() ||
        bytes.size() - cursor < chunk_header_size)
      return failure("truncated sparse chunk header", cursor);

    const std::uint16_t type = read_u16(bytes, cursor);
    const std::uint32_t chunk_blocks = read_u32(bytes, cursor + 4);
    const std::uint32_t total_size = read_u32(bytes, cursor + 8);

    std::uint64_t chunk_output_size = 0;
    if (multiply_overflow(chunk_blocks, block_size, chunk_output_size))
      return failure("sparse chunk output size overflows uint64", cursor + 4);

    std::uint64_t next_output_blocks = 0;
    if (add_overflow(output_blocks, chunk_blocks, next_output_blocks) ||
        next_output_blocks > total_blocks)
      return failure("sparse chunks exceed declared output block count",
                     cursor + 4);

    const std::uint64_t minimum_total_size =
        static_cast<std::uint64_t>(chunk_header_size);
    if (total_size < minimum_total_size ||
        total_size > bytes.size() - cursor)
      return failure("invalid or truncated sparse chunk payload", cursor + 8);

    const std::size_t payload = cursor + chunk_header_size;
    const std::size_t payload_size =
        static_cast<std::size_t>(total_size - chunk_header_size);

    SparseImageChunk chunk;
    chunk.output_blocks = chunk_blocks;
    chunk.logical_offset = output_blocks * block_size;
    chunk.logical_size = chunk_output_size;
    chunk.payload_offset = payload;

    if (type == kRaw) {
      if (chunk_blocks == 0 || payload_size != chunk_output_size)
        return failure("RAW chunk payload size does not match its block count",
                       cursor);
      chunk.type = SparseChunkType::kRaw;
      crc = crc32_update(
          crc, bytes.subspan(payload, static_cast<std::size_t>(payload_size)));
    } else if (type == kFill) {
      if (chunk_blocks == 0 || payload_size != 4)
        return failure("FILL chunk must contain exactly one 4-byte pattern",
                       cursor);
      chunk.type = SparseChunkType::kFill;
      chunk.fill_word = read_u32(bytes, payload);
      crc = crc32_fill(crc, chunk.fill_word, chunk_output_size);
    } else if (type == kDontCare) {
      if (chunk_blocks == 0 || payload_size != 0)
        return failure("DONT_CARE chunk must not contain payload bytes", cursor);
      chunk.type = SparseChunkType::kDontCare;
      crc = crc32_zeros(crc, chunk_output_size);
    } else if (type == kCrc32) {
      if (chunk_blocks != 0 || payload_size != 4)
        return failure("CRC32 chunk must have zero blocks and a 4-byte checksum",
                       cursor);
      const std::uint32_t expected = read_u32(bytes, payload);
      if (~crc != expected)
        return failure("sparse chunk CRC32 does not match expanded output",
                       payload);
      // CRC chunks describe the stream at this point and do not add output blocks.
      chunk.type = SparseChunkType::kCrc32;
      chunk.logical_offset = output_blocks * block_size;
      chunk.logical_size = 0;
    } else {
      return failure("unknown Android sparse chunk type", cursor);
    }

    image.chunks_.push_back(chunk);
    output_blocks = next_output_blocks;
    cursor += total_size;
  }

  if (output_blocks != total_blocks)
    return failure("sparse chunks do not produce the declared block count",
                   cursor);
  if (cursor != bytes.size())
    return failure("unexpected trailing bytes after sparse chunks", cursor);
  if (image_checksum != 0 && ~crc != image_checksum)
    return failure("sparse image header checksum does not match expanded output",
                   24);

  SparseImageParseResult result;
  result.image = std::move(image);
  return result;
}

std::uint64_t SparseImage::logical_size() const noexcept {
  return logical_size_;
}

std::uint32_t SparseImage::block_size() const noexcept {
  return block_size_;
}

std::uint32_t SparseImage::block_count() const noexcept {
  return block_count_;
}

std::uint32_t SparseImage::image_checksum() const noexcept {
  return image_checksum_;
}

std::span<const SparseImageChunk> SparseImage::chunks() const noexcept {
  return chunks_;
}

bool SparseImage::read(std::uint64_t offset,
                       std::span<std::uint8_t> destination) const noexcept {
  if (offset > logical_size_ ||
      destination.size() > logical_size_ - offset)
    return false;
  if (destination.empty()) return true;

  std::fill(destination.begin(), destination.end(), 0);
  const std::uint64_t request_end = offset + destination.size();

  for (const SparseImageChunk& chunk : chunks_) {
    if (chunk.logical_size == 0) continue;
    const std::uint64_t chunk_end = chunk.logical_offset + chunk.logical_size;
    if (chunk_end <= offset || chunk.logical_offset >= request_end) continue;

    const std::uint64_t begin = std::max(offset, chunk.logical_offset);
    const std::uint64_t end = std::min(request_end, chunk_end);
    const std::size_t destination_offset =
        static_cast<std::size_t>(begin - offset);
    const std::size_t length = static_cast<std::size_t>(end - begin);

    if (chunk.type == SparseChunkType::kRaw) {
      const std::size_t source_offset =
          chunk.payload_offset +
          static_cast<std::size_t>(begin - chunk.logical_offset);
      std::copy_n(source_.begin() + static_cast<std::ptrdiff_t>(source_offset),
                  length,
                  destination.begin() +
                      static_cast<std::ptrdiff_t>(destination_offset));
    } else if (chunk.type == SparseChunkType::kFill) {
      const std::array<std::uint8_t, 4> pattern{
          static_cast<std::uint8_t>(chunk.fill_word),
          static_cast<std::uint8_t>(chunk.fill_word >> 8U),
          static_cast<std::uint8_t>(chunk.fill_word >> 16U),
          static_cast<std::uint8_t>(chunk.fill_word >> 24U)};
      const std::uint64_t relative = begin - chunk.logical_offset;
      for (std::size_t i = 0; i < length; ++i) {
        destination[destination_offset + i] =
            pattern[static_cast<std::size_t>((relative + i) & 3U)];
      }
    }
  }
  return true;
}

}  // namespace zerodroid::gsi
