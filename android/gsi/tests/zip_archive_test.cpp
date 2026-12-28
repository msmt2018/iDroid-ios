// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/zip_archive.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

class MemorySource final : public zerodroid::gsi::ZipRandomAccessSource {
 public:
  explicit MemorySource(std::vector<std::uint8_t> bytes)
      : bytes_(std::move(bytes)) {}

  std::uint64_t size() const noexcept override { return bytes_.size(); }

  bool read_at(std::uint64_t offset,
               std::span<std::uint8_t> destination) const noexcept override {
    if (offset > bytes_.size() ||
        destination.size() > bytes_.size() - static_cast<std::size_t>(offset)) {
      return false;
    }
    std::copy_n(bytes_.data() + static_cast<std::size_t>(offset),
                destination.size(), destination.data());
    return true;
  }

 private:
  std::vector<std::uint8_t> bytes_;
};

class VectorSink final : public zerodroid::gsi::ZipOutputSink {
 public:
  bool write(std::span<const std::uint8_t> bytes) override {
    data.insert(data.end(), bytes.begin(), bytes.end());
    return true;
  }
  std::vector<std::uint8_t> data;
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

std::uint32_t crc32(const std::string& value) {
  std::uint32_t crc = 0xffffffffU;
  for (const unsigned char byte : value) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return crc ^ 0xffffffffU;
}

std::vector<std::uint8_t> make_zip_members(
    const std::vector<std::pair<std::string, std::string>>& members) {
  std::vector<std::uint8_t> bytes;
  struct CentralRecord {
    std::string name;
    std::uint32_t crc;
    std::uint32_t size;
    std::uint32_t local_offset;
  };
  std::vector<CentralRecord> central_records;
  for (const auto& [name, payload] : members) {
    const std::uint32_t crc = crc32(payload);
    const std::uint32_t local_offset =
        static_cast<std::uint32_t>(bytes.size());
    put32(bytes, 0x04034b50U);
    put16(bytes, 20);
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, 0);
    put32(bytes, crc);
    put32(bytes, static_cast<std::uint32_t>(payload.size()));
    put32(bytes, static_cast<std::uint32_t>(payload.size()));
    put16(bytes, static_cast<std::uint16_t>(name.size()));
    put16(bytes, 0);
    bytes.insert(bytes.end(), name.begin(), name.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    central_records.push_back({name, crc,
                               static_cast<std::uint32_t>(payload.size()),
                               local_offset});
  }

  const std::uint32_t central_offset = static_cast<std::uint32_t>(bytes.size());
  for (const auto& record : central_records) {
    put32(bytes, 0x02014b50U);
    put16(bytes, 0x0314);
    put16(bytes, 20);
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, 0);
    put32(bytes, record.crc);
    put32(bytes, record.size);
    put32(bytes, record.size);
    put16(bytes, static_cast<std::uint16_t>(record.name.size()));
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, 0);
    put32(bytes, 0100644U << 16U);
    put32(bytes, record.local_offset);
    bytes.insert(bytes.end(), record.name.begin(), record.name.end());
  }

  const std::uint32_t central_size =
      static_cast<std::uint32_t>(bytes.size()) - central_offset;
  put32(bytes, 0x06054b50U);
  put16(bytes, 0);
  put16(bytes, 0);
  put16(bytes, static_cast<std::uint16_t>(central_records.size()));
  put16(bytes, static_cast<std::uint16_t>(central_records.size()));
  put32(bytes, central_size);
  put32(bytes, central_offset);
  put16(bytes, 0);
  return bytes;
}

std::vector<std::uint8_t> make_zip(const std::string& name,
                                   const std::string& payload) {
  return make_zip_members({{name, payload}});
}

void test_stored_system_image_extracts_and_checks_crc() {
  const std::string payload = "synthetic-gsi-image";
  auto source = std::make_shared<MemorySource>(make_zip("system.img", payload));
  auto parsed = zerodroid::gsi::ZipArchive::open(source);
  assert(parsed.ok());
  assert(parsed.archive->find_system_image() != nullptr);

  VectorSink sink;
  std::string error;
  assert(parsed.archive->extract_system_image(sink, nullptr, 1024, error));
  assert(std::string(sink.data.begin(), sink.data.end()) == payload);
}

void test_multiple_partition_images_can_be_found_and_extracted() {
  const std::string system_payload = "system-image-bytes";
  const std::string vendor_payload = "vendor-image-bytes";
  auto source = std::make_shared<MemorySource>(make_zip_members({
      {"system.img", system_payload},
      {"vendor.img", vendor_payload},
      {"product.img", "product-image-bytes"}}));
  const auto parsed = zerodroid::gsi::ZipArchive::open(source);
  assert(parsed.ok());
  const auto* vendor = parsed.archive->find_partition_image("vendor");
  assert(vendor != nullptr);
  assert(parsed.archive->find_partition_image("product") != nullptr);
  assert(parsed.archive->find_partition_image("odm") == nullptr);

  auto forged = *vendor;
  forged.uncompressed_size = 1;
  forged.crc32 = 0;
  VectorSink sink;
  std::string error;
  assert(parsed.archive->extract_entry(forged, sink, nullptr, 1024, error));
  assert(std::string(sink.data.begin(), sink.data.end()) == vendor_payload);
}

void test_path_traversal_is_rejected() {
  auto source = std::make_shared<MemorySource>(
      make_zip("../system.img", "payload"));
  auto parsed = zerodroid::gsi::ZipArchive::open(source);
  assert(!parsed.ok());
}

void test_missing_system_image_is_rejected() {
  auto source = std::make_shared<MemorySource>(
      make_zip("META-INF/com/android/metadata", "payload"));
  auto parsed = zerodroid::gsi::ZipArchive::open(source);
  assert(!parsed.ok());
}

void test_local_crc_mismatch_is_rejected_during_parse() {
  auto bytes = make_zip("system.img", "payload");
  bytes[14] ^= 0x01U;
  auto source = std::make_shared<MemorySource>(std::move(bytes));
  const auto parsed = zerodroid::gsi::ZipArchive::open(source);
  assert(!parsed.ok());
}

void test_unsupported_central_method_is_rejected() {
  auto bytes = make_zip("system.img", "payload");
  const std::size_t eocd = bytes.size() - 22;
  const std::uint32_t central_offset =
      static_cast<std::uint32_t>(bytes[eocd + 16]) |
      (static_cast<std::uint32_t>(bytes[eocd + 17]) << 8U) |
      (static_cast<std::uint32_t>(bytes[eocd + 18]) << 16U) |
      (static_cast<std::uint32_t>(bytes[eocd + 19]) << 24U);
  bytes[central_offset + 10] ^= 0x01U;
  const auto parsed = zerodroid::gsi::ZipArchive::open(
      std::make_shared<MemorySource>(std::move(bytes)));
  assert(!parsed.ok());
}

void test_extraction_limit_is_enforced() {
  auto source = std::make_shared<MemorySource>(
      make_zip("system.img", "payload"));
  auto parsed = zerodroid::gsi::ZipArchive::open(source);
  assert(parsed.ok());
  VectorSink sink;
  std::string error;
  assert(!parsed.archive->extract_system_image(sink, nullptr, 2, error));
}

}  // namespace

int main() {
  test_stored_system_image_extracts_and_checks_crc();
  test_multiple_partition_images_can_be_found_and_extracted();
  test_path_traversal_is_rejected();
  test_missing_system_image_is_rejected();
  test_extraction_limit_is_enforced();
  test_local_crc_mismatch_is_rejected_during_parse();
  test_unsupported_central_method_is_rejected();
  return 0;
}
