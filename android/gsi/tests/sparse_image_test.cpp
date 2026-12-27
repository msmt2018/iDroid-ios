// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/sparse_image.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <vector>

namespace {

void put16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
  bytes.push_back(static_cast<std::uint8_t>(value));
  bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
}

void put32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
  bytes.push_back(static_cast<std::uint8_t>(value));
  bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
  bytes.push_back(static_cast<std::uint8_t>(value >> 16U));
  bytes.push_back(static_cast<std::uint8_t>(value >> 24U));
}

void put_file_header(std::vector<std::uint8_t>& bytes,
                     std::uint32_t blocks, std::uint32_t chunks,
                     std::uint32_t checksum = 0) {
  put32(bytes, zerodroid::gsi::SparseImage::kMagic);
  put16(bytes, 1);
  put16(bytes, 0);
  put16(bytes, 28);
  put16(bytes, 12);
  put32(bytes, 4);
  put32(bytes, blocks);
  put32(bytes, chunks);
  put32(bytes, checksum);
}

void put_chunk_header(std::vector<std::uint8_t>& bytes, std::uint16_t type,
                      std::uint32_t blocks, std::uint32_t total_size) {
  put16(bytes, type);
  put16(bytes, 0);
  put32(bytes, blocks);
  put32(bytes, total_size);
}

std::vector<std::uint8_t> make_image() {
  std::vector<std::uint8_t> bytes;
  put_file_header(bytes, 4, 3);
  put_chunk_header(bytes, 0xcac1, 1, 16);
  bytes.insert(bytes.end(), {1, 2, 3, 4});
  put_chunk_header(bytes, 0xcac2, 1, 16);
  put32(bytes, 0x44332211U);
  put_chunk_header(bytes, 0xcac3, 2, 12);
  return bytes;
}

}  // namespace

int main() {
  using zerodroid::gsi::SparseImage;

  const std::vector<std::uint8_t> bytes = make_image();
  auto parsed = SparseImage::parse(bytes);
  assert(parsed.ok());
  assert(parsed.image->block_size() == 4);
  assert(parsed.image->block_count() == 4);
  assert(parsed.image->logical_size() == 16);

  std::array<std::uint8_t, 16> output{};
  assert(parsed.image->read(0, output));
  const std::array<std::uint8_t, 16> expected{
      1, 2, 3, 4, 0x11, 0x22, 0x33, 0x44,
      0, 0, 0, 0, 0, 0, 0, 0};
  assert(output == expected);

  std::array<std::uint8_t, 6> slice{};
  assert(parsed.image->read(2, slice));
  const std::array<std::uint8_t, 6> expected_slice{
      3, 4, 0x11, 0x22, 0x33, 0x44};
  assert(slice == expected_slice);
  assert(!parsed.image->read(15, slice));

  auto bad_magic = bytes;
  bad_magic[0] = 0;
  assert(!SparseImage::parse(bad_magic).ok());

  auto truncated = bytes;
  truncated.pop_back();
  assert(!SparseImage::parse(truncated).ok());

  auto wrong_block_count = bytes;
  wrong_block_count[16] = 5;
  assert(!SparseImage::parse(wrong_block_count).ok());

  auto unknown_chunk = bytes;
  unknown_chunk[28] = 0xff;
  unknown_chunk[29] = 0xff;
  assert(!SparseImage::parse(unknown_chunk).ok());

  auto trailing = bytes;
  trailing.push_back(0);
  assert(!SparseImage::parse(trailing).ok());

  return 0;
}
