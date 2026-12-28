// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/sparse_image_stream.h"

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace zerodroid::gsi {
namespace {

constexpr std::uint32_t kSparseMagic = 0xed26ff3aU;
constexpr std::uint16_t kMajorVersion = 1;
constexpr std::size_t kMinimumFileHeader = 28;
constexpr std::size_t kMinimumChunkHeader = 12;
constexpr std::uint16_t kRaw = 0xcac1;
constexpr std::uint16_t kFill = 0xcac2;
constexpr std::uint16_t kDontCare = 0xcac3;
constexpr std::uint16_t kCrc32 = 0xcac4;

bool read_bytes(const GuestImageSource& source, std::uint64_t offset,
                void* destination, std::size_t length, std::string& error) {
  if (offset > source.size() || length > source.size() - offset) {
    error = "sparse input range exceeds source size";
    return false;
  }
  return source.read_at(offset, destination, length, error);
}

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

std::uint32_t crc_update(std::uint32_t crc,
                         std::span<const std::uint8_t> bytes) noexcept {
  for (const auto byte : bytes) {
    crc ^= byte;
    for (unsigned bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return crc;
}

SparseImageStreamResult fail(std::string message, bool cancelled = false,
                             std::uint64_t expanded = 0) {
  return {.success = false,
          .cancelled = cancelled,
          .expanded_bytes = expanded,
          .crc32 = 0,
          .error = std::move(message)};
}

}  // namespace

SparseImageStreamResult SparseImageStream::expand(
    const GuestImageSource& source, SparseImageStreamSink& sink,
    const SparseImageStreamOptions& options) const {
  if (options.maximum_logical_bytes == 0 || options.buffer_bytes == 0 ||
      options.buffer_bytes > 1024U * 1024U) {
    return fail("sparse stream limits are outside supported bounds");
  }
  if (options.cancellation != nullptr &&
      options.cancellation->load(std::memory_order_relaxed)) {
    return fail("sparse expansion cancelled before execution", true);
  }
  std::array<std::uint8_t, kMinimumFileHeader> fixed{};
  std::string error;
  if (!read_bytes(source, 0, fixed.data(), fixed.size(), error)) {
    return fail(error.empty() ? "unable to read sparse file header" : error);
  }
  if (u32(fixed.data()) != kSparseMagic) return fail("invalid sparse image magic");
  if (u16(fixed.data() + 4) != kMajorVersion || u16(fixed.data() + 6) != 0) {
    return fail("unsupported Android sparse image version");
  }
  const std::uint16_t file_header_size = u16(fixed.data() + 8);
  const std::uint16_t chunk_header_size = u16(fixed.data() + 10);
  const std::uint32_t block_size = u32(fixed.data() + 12);
  const std::uint32_t total_blocks = u32(fixed.data() + 16);
  const std::uint32_t total_chunks = u32(fixed.data() + 20);
  const std::uint32_t image_checksum = u32(fixed.data() + 24);
  if (file_header_size < kMinimumFileHeader || file_header_size > source.size() ||
      chunk_header_size < kMinimumChunkHeader) {
    return fail("invalid sparse header size");
  }
  if (block_size < 4 || (block_size & (block_size - 1U)) != 0 ||
      (block_size & 3U) != 0 || total_blocks == 0 || total_chunks == 0) {
    return fail("invalid sparse block geometry");
  }
  if (total_chunks > (source.size() - file_header_size) / chunk_header_size) {
    return fail("declared sparse chunk count cannot fit in source");
  }
  if (total_blocks > std::numeric_limits<std::uint64_t>::max() / block_size) {
    return fail("sparse logical image size overflows");
  }
  const std::uint64_t logical_size =
      static_cast<std::uint64_t>(total_blocks) * block_size;
  if (logical_size > options.maximum_logical_bytes) {
    return fail("sparse logical image exceeds configured limit");
  }

  std::vector<std::uint8_t> buffer(options.buffer_bytes);
  std::array<std::uint8_t, 4> fill{};
  std::array<std::uint8_t, 4> checksum_bytes{};
  std::array<std::uint8_t, kMinimumChunkHeader> chunk_fixed{};
  std::uint64_t cursor = file_header_size;
  std::uint64_t output_blocks = 0;
  std::uint64_t expanded = 0;
  std::uint32_t crc = 0xffffffffU;

  auto cancelled = [&]() {
    return options.cancellation != nullptr &&
           options.cancellation->load(std::memory_order_relaxed);
  };
  auto publish = [&](std::uint32_t chunks) {
    if (options.on_progress) {
      options.on_progress({expanded, logical_size, chunks, total_chunks});
    }
  };
  auto emit = [&](std::span<const std::uint8_t> bytes) -> bool {
    if (cancelled()) return false;
    if (!sink.write(bytes)) {
      error = "sparse output sink rejected expanded bytes";
      return false;
    }
    crc = crc_update(crc, bytes);
    expanded += bytes.size();
    return true;
  };

  for (std::uint32_t index = 0; index < total_chunks; ++index) {
    if (cancelled()) return fail("sparse expansion cancelled", true, expanded);
    if (!read_bytes(source, cursor, chunk_fixed.data(), chunk_fixed.size(), error)) {
      return fail(error.empty() ? "unable to read sparse chunk header" : error,
                  false, expanded);
    }
    const std::uint16_t type = u16(chunk_fixed.data());
    const std::uint32_t chunk_blocks = u32(chunk_fixed.data() + 4);
    const std::uint32_t total_size = u32(chunk_fixed.data() + 8);
    const std::uint64_t payload_offset = cursor + chunk_header_size;
    if (total_size < chunk_header_size || total_size > source.size() - cursor) {
      return fail("invalid or truncated sparse chunk", false, expanded);
    }
    if (chunk_blocks > total_blocks - output_blocks) {
      return fail("sparse chunks exceed declared output block count", false,
                  expanded);
    }
    const std::uint64_t chunk_bytes =
        static_cast<std::uint64_t>(chunk_blocks) * block_size;
    const std::uint64_t payload_bytes = total_size - chunk_header_size;

    if (type == kRaw) {
      if (chunk_blocks == 0 || payload_bytes != chunk_bytes) {
        return fail("RAW chunk size does not match declared blocks", false,
                    expanded);
      }
      std::uint64_t remaining = chunk_bytes;
      std::uint64_t input = payload_offset;
      while (remaining != 0) {
        const std::size_t step = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        if (!read_bytes(source, input, buffer.data(), step, error)) {
          return fail(error.empty() ? "unable to read RAW chunk" : error,
                      false, expanded);
        }
        if (!emit(std::span<const std::uint8_t>(buffer.data(), step))) {
          return fail(cancelled() ? "sparse expansion cancelled" : error,
                      cancelled(), expanded);
        }
        input += step;
        remaining -= step;
      }
      output_blocks += chunk_blocks;
    } else if (type == kFill) {
      if (chunk_blocks == 0 || payload_bytes != 4 ||
          !read_bytes(source, payload_offset, fill.data(), fill.size(), error)) {
        return fail("invalid FILL chunk payload", false, expanded);
      }
      for (unsigned i = 0; i < 4; ++i) buffer[i] = fill[i];
      std::size_t phase = 0;
      std::uint64_t remaining = chunk_bytes;
      while (remaining != 0) {
        const std::size_t step = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        for (std::size_t i = 0; i < step; ++i) {
          buffer[i] = fill[phase];
          phase = (phase + 1U) & 3U;
        }
        if (!emit(std::span<const std::uint8_t>(buffer.data(), step))) {
          return fail(cancelled() ? "sparse expansion cancelled" : error,
                      cancelled(), expanded);
        }
        remaining -= step;
      }
      output_blocks += chunk_blocks;
    } else if (type == kDontCare) {
      if (chunk_blocks == 0 || payload_bytes != 0) {
        return fail("invalid DONT_CARE chunk payload", false, expanded);
      }
      std::fill(buffer.begin(), buffer.end(), 0);
      std::uint64_t remaining = chunk_bytes;
      while (remaining != 0) {
        const std::size_t step = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        if (!emit(std::span<const std::uint8_t>(buffer.data(), step))) {
          return fail(cancelled() ? "sparse expansion cancelled" : error,
                      cancelled(), expanded);
        }
        remaining -= step;
      }
      output_blocks += chunk_blocks;
    } else if (type == kCrc32) {
      if (chunk_blocks != 0 || payload_bytes != 4 ||
          !read_bytes(source, payload_offset, checksum_bytes.data(),
                      checksum_bytes.size(), error)) {
        return fail("invalid CRC32 chunk payload", false, expanded);
      }
      if (~crc != u32(checksum_bytes.data())) {
        return fail("sparse chunk CRC32 does not match expanded output", false,
                    expanded);
      }
    } else {
      return fail("unknown Android sparse chunk type", false, expanded);
    }

    cursor += total_size;
    publish(index + 1U);
  }

  if (output_blocks != total_blocks || expanded != logical_size) {
    return fail("sparse chunks do not produce the declared logical image",
                false, expanded);
  }
  if (cursor != source.size()) {
    return fail("unexpected trailing bytes after sparse chunks", false,
                expanded);
  }
  const std::uint32_t final_crc = ~crc;
  if (image_checksum != 0 && final_crc != image_checksum) {
    return fail("sparse image header checksum does not match expanded output",
                false, expanded);
  }
  return {.success = true,
          .cancelled = false,
          .expanded_bytes = expanded,
          .crc32 = final_crc,
          .error = {}};
}

}  // namespace zerodroid::gsi
