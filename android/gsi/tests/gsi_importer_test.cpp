// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_importer.h"

#include <algorithm>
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

class MemoryTransaction final : public zerodroid::gsi::GsiImageWriteTransaction {
 public:
  explicit MemoryTransaction(bool& committed, bool& rolled_back)
      : committed_(committed), rolled_back_(rolled_back) {}
  bool write(std::span<const std::uint8_t> bytes) override {
    data.insert(data.end(), bytes.begin(), bytes.end());
    return true;
  }
  bool commit(std::string&) override {
    committed_ = true;
    return true;
  }
  void rollback() noexcept override {
    rolled_back_ = true;
    data.clear();
  }
  std::vector<std::uint8_t> data;
 private:
  bool& committed_;
  bool& rolled_back_;
};

class MemoryStorage final : public zerodroid::gsi::GsiImportStorage {
 public:
  std::unique_ptr<zerodroid::gsi::GsiImageWriteTransaction>
  begin_system_image(std::string&) override {
    return std::make_unique<MemoryTransaction>(committed, rolled_back);
  }
  bool committed = false;
  bool rolled_back = false;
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
std::vector<std::uint8_t> make_zip(const std::string& payload) {
  const std::string name = "system.img";
  const std::uint32_t crc = crc32(payload);
  std::vector<std::uint8_t> bytes;
  put32(bytes, 0x04034b50U); put16(bytes, 20); put16(bytes, 0);
  put16(bytes, 0); put16(bytes, 0); put16(bytes, 0);
  put32(bytes, crc); put32(bytes, payload.size()); put32(bytes, payload.size());
  put16(bytes, name.size()); put16(bytes, 0);
  bytes.insert(bytes.end(), name.begin(), name.end());
  bytes.insert(bytes.end(), payload.begin(), payload.end());
  const auto central_offset = static_cast<std::uint32_t>(bytes.size());
  put32(bytes, 0x02014b50U); put16(bytes, 0x0314); put16(bytes, 20);
  put16(bytes, 0); put16(bytes, 0); put16(bytes, 0); put16(bytes, 0);
  put32(bytes, crc); put32(bytes, payload.size()); put32(bytes, payload.size());
  put16(bytes, name.size()); put16(bytes, 0); put16(bytes, 0);
  put16(bytes, 0); put16(bytes, 0); put32(bytes, 0100644U << 16U);
  put32(bytes, 0);
  bytes.insert(bytes.end(), name.begin(), name.end());
  const auto central_size =
      static_cast<std::uint32_t>(bytes.size()) - central_offset;
  put32(bytes, 0x06054b50U); put16(bytes, 0); put16(bytes, 0);
  put16(bytes, 1); put16(bytes, 1); put32(bytes, central_size);
  put32(bytes, central_offset); put16(bytes, 0);
  return bytes;
}

void write32(std::vector<std::uint8_t>& bytes, std::size_t offset,
             std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8) {
    bytes[offset + shift / 8] = static_cast<std::uint8_t>(value >> shift);
  }
}

std::vector<std::uint8_t> make_bad_crc_zip(const std::string& payload) {
  auto bytes = make_zip(payload);
  const std::size_t eocd = bytes.size() - 22;
  const std::uint32_t central_offset =
      static_cast<std::uint32_t>(bytes[eocd + 16]) |
      (static_cast<std::uint32_t>(bytes[eocd + 17]) << 8U) |
      (static_cast<std::uint32_t>(bytes[eocd + 18]) << 16U) |
      (static_cast<std::uint32_t>(bytes[eocd + 19]) << 24U);
  const std::uint32_t wrong_crc = crc32(payload) ^ 0x01000000U;
  write32(bytes, 14, wrong_crc);
  write32(bytes, central_offset + 16, wrong_crc);
  return bytes;
}

void test_crc_failure_rolls_back_transaction() {
  auto source = std::make_shared<MemorySource>(make_bad_crc_zip("guest-image"));
  MemoryStorage storage;
  const zerodroid::gsi::GsiImporter importer(1024);
  const auto result = importer.import_zip(source, nullptr, storage);
  assert(!result.success);
  assert(!storage.committed);
  assert(storage.rolled_back);
}

void test_success_commits_transaction() {
  auto source = std::make_shared<MemorySource>(make_zip("guest-image"));
  MemoryStorage storage;
  const zerodroid::gsi::GsiImporter importer(1024);
  const auto result = importer.import_zip(source, nullptr, storage);
  assert(result.success);
  assert(result.imported_bytes == 11);
  assert(storage.committed);
  assert(!storage.rolled_back);
}

void test_limit_failure_does_not_start_transaction() {
  auto source = std::make_shared<MemorySource>(make_zip("guest-image"));
  MemoryStorage storage;
  const zerodroid::gsi::GsiImporter importer(2);
  const auto result = importer.import_zip(source, nullptr, storage);
  assert(!result.success);
  assert(!storage.committed);
  assert(!storage.rolled_back);
}

}  // namespace

int main() {
  test_success_commits_transaction();
  test_crc_failure_rolls_back_transaction();
  test_limit_failure_does_not_start_transaction();
  return 0;
}
