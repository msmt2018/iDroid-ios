// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/sparse_image_stream.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace zerodroid::gsi;

class MemorySource final : public GuestImageSource {
 public:
  explicit MemorySource(std::vector<std::uint8_t> bytes)
      : bytes_(std::move(bytes)) {}
  std::uint64_t size() const noexcept override { return bytes_.size(); }
  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes_.size() || length > bytes_.size() - offset) {
      error = "out of range";
      return false;
    }
    std::copy_n(bytes_.data() + static_cast<std::size_t>(offset), length,
                static_cast<std::uint8_t*>(destination));
    return true;
  }
 private:
  std::vector<std::uint8_t> bytes_;
};

class VectorSink final : public SparseImageStreamSink {
 public:
  bool write(std::span<const std::uint8_t> bytes) override {
    output.insert(output.end(), bytes.begin(), bytes.end());
    return true;
  }
  std::vector<std::uint8_t> output;
};

void put16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value));
  out.push_back(static_cast<std::uint8_t>(value >> 8U));
}
void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8) {
    out.push_back(static_cast<std::uint8_t>(value >> shift));
  }
}
std::uint32_t crc32(const std::vector<std::uint8_t>& bytes) {
  std::uint32_t crc = 0xffffffffU;
  for (const auto byte : bytes) {
    crc ^= byte;
    for (unsigned bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return ~crc;
}
std::vector<std::uint8_t> make_sparse() {
  std::vector<std::uint8_t> expanded(16, 0);
  expanded[0] = 1; expanded[1] = 2; expanded[2] = 3; expanded[3] = 4;
  for (std::size_t i = 4; i < 8; ++i) expanded[i] = 0xaa;
  const auto checksum = crc32(expanded);
  std::vector<std::uint8_t> out;
  put32(out, 0xed26ff3aU); put16(out, 1); put16(out, 0);
  put16(out, 28); put16(out, 12); put32(out, 4);
  put32(out, 4); put32(out, 4); put32(out, checksum);
  put16(out, 0xcac1); put16(out, 0); put32(out, 1); put32(out, 16);
  out.insert(out.end(), {1, 2, 3, 4});
  put16(out, 0xcac2); put16(out, 0); put32(out, 1); put32(out, 16);
  put32(out, 0xaaaaaaaaU);
  put16(out, 0xcac3); put16(out, 0); put32(out, 2); put32(out, 12);
  put16(out, 0xcac4); put16(out, 0); put32(out, 0); put32(out, 16);
  put32(out, checksum);
  return out;
}

void test_expands_all_chunk_types_and_verifies_crc() {
  MemorySource source(make_sparse());
  VectorSink sink;
  std::vector<SparseImageStreamProgress> progress;
  SparseImageStreamOptions options;
  options.buffer_bytes = 3;
  options.on_progress = [&progress](const auto& value) {
    progress.push_back(value);
  };
  const auto result = SparseImageStream{}.expand(source, sink, options);
  assert(result.success);
  assert(result.expanded_bytes == 16);
  assert(result.crc32 == crc32(sink.output));
  assert(sink.output.size() == 16);
  assert((sink.output == std::vector<std::uint8_t>{
      1, 2, 3, 4, 0xaa, 0xaa, 0xaa, 0xaa,
      0, 0, 0, 0, 0, 0, 0, 0}));
  assert(progress.size() == 4);
  assert(progress.back().completed_bytes == 16);
}

void test_rejects_corrupt_header_checksum() {
  auto bytes = make_sparse();
  bytes[24] ^= 0x01;
  MemorySource source(std::move(bytes));
  VectorSink sink;
  const auto result = SparseImageStream{}.expand(source, sink);
  assert(!result.success);
}

void test_cancellation_stops_before_writing_next_chunk() {
  MemorySource source(make_sparse());
  VectorSink sink;
  std::atomic_bool cancellation{false};
  SparseImageStreamOptions options;
  options.cancellation = &cancellation;
  options.on_progress = [&cancellation](const auto& progress) {
    if (progress.completed_chunks == 1) {
      cancellation.store(true, std::memory_order_relaxed);
    }
  };
  const auto result = SparseImageStream{}.expand(source, sink, options);
  assert(!result.success);
  assert(result.cancelled);
  assert(sink.output.size() == 4);
}

void test_rejects_trailing_bytes() {
  auto bytes = make_sparse();
  bytes.push_back(0);
  MemorySource source(std::move(bytes));
  VectorSink sink;
  const auto result = SparseImageStream{}.expand(source, sink);
  assert(!result.success);
}

}  // namespace

int main() {
  test_expands_all_chunk_types_and_verifies_crc();
  test_rejects_corrupt_header_checksum();
  test_cancellation_stops_before_writing_next_chunk();
  test_rejects_trailing_bytes();
  return 0;
}
