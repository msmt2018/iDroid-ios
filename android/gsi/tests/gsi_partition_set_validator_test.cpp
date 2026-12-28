// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_set_validator.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

class MemoryImage final : public zerodroid::gsi::GuestImageSource {
 public:
  explicit MemoryImage(std::size_t size = 16384) : bytes(size, 0) {
    if (bytes.size() >= 2048) {
      put32(1024 + 4, 4);
      put32(1024 + 24, 2);
      put16(1024 + 56, 0xEF53);
      put32(1024 + 96, 0);
    }
  }

  std::uint64_t size() const noexcept override { return bytes.size(); }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes.size() || length > bytes.size() - offset) {
      error = "out of range";
      return false;
    }
    std::copy_n(bytes.data() + static_cast<std::size_t>(offset), length,
                static_cast<std::uint8_t*>(destination));
    return true;
  }

  void put16(std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
  }

  void put32(std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    }
  }

  std::vector<std::uint8_t> bytes;
};

using namespace zerodroid::gsi;

void test_system_only_gsi_is_valid() {
  MemoryImage system;
  const GsiPartitionSetValidator validator;
  const auto report = validator.validate({{"system", &system}});
  assert(report.valid);
  assert(report.partitions.size() == 1);
  assert(report.partitions.front().canonical_name == "system");
}

void test_complete_partition_set_is_valid() {
  MemoryImage system, vendor, product;
  GsiPartitionSetPolicy policy;
  policy.required_partitions = {"system", "vendor"};
  const GsiPartitionSetValidator validator(policy);
  const auto report = validator.validate({
      {"system_a", &system, GuestFilesystemType::kExt4},
      {"vendor_a", &vendor, GuestFilesystemType::kExt4},
      {"product", &product, GuestFilesystemType::kExt4},
  });
  assert(report.valid);
  assert(report.partitions.size() == 3);
}

void test_missing_required_vendor_is_rejected() {
  MemoryImage system;
  GsiPartitionSetPolicy policy;
  policy.required_partitions = {"system", "vendor"};
  const GsiPartitionSetValidator validator(policy);
  const auto report = validator.validate({{"system", &system}});
  assert(!report.valid);
  assert(!report.issues.empty());
}

void test_slot_duplicates_are_rejected() {
  MemoryImage system_a, system_b;
  const GsiPartitionSetValidator validator;
  const auto report = validator.validate({
      {"system_a", &system_a},
      {"system_b", &system_b},
  });
  assert(!report.valid);
}

void test_unknown_partition_is_rejected() {
  MemoryImage system;
  const GsiPartitionSetValidator validator;
  const auto report = validator.validate({
      {"system", &system},
      {"boot", &system},
  });
  assert(!report.valid);
}

void test_filesystem_mismatch_is_rejected() {
  MemoryImage system;
  const GsiPartitionSetValidator validator;
  const auto report = validator.validate({
      {"system", &system, GuestFilesystemType::kErofs},
  });
  assert(!report.valid);
}

void test_invalid_image_is_rejected() {
  MemoryImage invalid(1024);
  const GsiPartitionSetValidator validator;
  const auto report = validator.validate({{"system", &invalid}});
  assert(!report.valid);
}

}  // namespace

int main() {
  test_system_only_gsi_is_valid();
  test_complete_partition_set_is_valid();
  test_missing_required_vendor_is_rejected();
  test_slot_duplicates_are_rejected();
  test_unknown_partition_is_rejected();
  test_filesystem_mismatch_is_rejected();
  test_invalid_image_is_rejected();
  return 0;
}
