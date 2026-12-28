// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_import_execution.h"
#include "support/memory_ext4_image.h"
#include "zerodroid/gsi/sha256.h"
#include "zerodroid/gsi/zip_archive.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace zerodroid::gsi;

using MemoryImage = zerodroid::gsi::test_support::MemoryExt4Image;

class MemoryGuestSource final : public GuestImageSource {
 public:
  explicit MemoryGuestSource(std::vector<std::uint8_t> bytes)
      : bytes_(std::move(bytes)) {}
  std::uint64_t size() const noexcept override { return bytes_.size(); }
  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes_.size() ||
        length > bytes_.size() - static_cast<std::size_t>(offset)) {
      error = "memory guest source read out of bounds";
      return false;
    }
    if (length != 0) {
      std::memcpy(destination, bytes_.data() + static_cast<std::size_t>(offset),
                  length);
    }
    return true;
  }
 private:
  std::vector<std::uint8_t> bytes_;
};

class MemoryZipSource final : public ZipRandomAccessSource {
 public:
  explicit MemoryZipSource(std::vector<std::uint8_t> bytes)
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

void zip_put16(std::vector<std::uint8_t>& output, std::uint16_t value) {
  output.push_back(static_cast<std::uint8_t>(value));
  output.push_back(static_cast<std::uint8_t>(value >> 8U));
}

void zip_put32(std::vector<std::uint8_t>& output, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8) {
    output.push_back(static_cast<std::uint8_t>(value >> shift));
  }
}

std::uint32_t zip_crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xffffffffU;
  for (const auto byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return crc ^ 0xffffffffU;
}

std::vector<std::uint8_t> make_sparse_image(
    const std::vector<std::uint8_t>& raw) {
  assert(!raw.empty() && raw.size() % 4096U == 0);
  const auto blocks = static_cast<std::uint32_t>(raw.size() / 4096U);
  const auto checksum = zip_crc32(raw);
  std::vector<std::uint8_t> output;
  zip_put32(output, 0xed26ff3aU);
  zip_put16(output, 1);
  zip_put16(output, 0);
  zip_put16(output, 28);
  zip_put16(output, 12);
  zip_put32(output, 4096);
  zip_put32(output, blocks);
  zip_put32(output, 1);
  zip_put32(output, checksum);
  zip_put16(output, 0xcac1);
  zip_put16(output, 0);
  zip_put32(output, blocks);
  zip_put32(output, static_cast<std::uint32_t>(12U + raw.size()));
  output.insert(output.end(), raw.begin(), raw.end());
  return output;
}

std::vector<std::uint8_t> make_zip_members(
    const std::vector<std::pair<std::string,
                                const std::vector<std::uint8_t>*>>& members) {
  struct CentralRecord {
    std::string name;
    std::uint32_t crc;
    std::uint32_t size;
    std::uint32_t local_offset;
  };
  std::vector<std::uint8_t> output;
  std::vector<CentralRecord> records;
  for (const auto& [name, payload] : members) {
    const auto crc = zip_crc32(*payload);
    const auto local_offset = static_cast<std::uint32_t>(output.size());
    zip_put32(output, 0x04034b50U);
    zip_put16(output, 20);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put32(output, crc);
    zip_put32(output, static_cast<std::uint32_t>(payload->size()));
    zip_put32(output, static_cast<std::uint32_t>(payload->size()));
    zip_put16(output, static_cast<std::uint16_t>(name.size()));
    zip_put16(output, 0);
    output.insert(output.end(), name.begin(), name.end());
    output.insert(output.end(), payload->begin(), payload->end());
    records.push_back({name, crc,
                       static_cast<std::uint32_t>(payload->size()),
                       local_offset});
  }
  const auto central_offset = static_cast<std::uint32_t>(output.size());
  for (const auto& record : records) {
    zip_put32(output, 0x02014b50U);
    zip_put16(output, 0x0314);
    zip_put16(output, 20);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put32(output, record.crc);
    zip_put32(output, record.size);
    zip_put32(output, record.size);
    zip_put16(output, static_cast<std::uint16_t>(record.name.size()));
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put16(output, 0);
    zip_put32(output, 0100644U << 16U);
    zip_put32(output, record.local_offset);
    output.insert(output.end(), record.name.begin(), record.name.end());
  }
  const auto central_size =
      static_cast<std::uint32_t>(output.size()) - central_offset;
  zip_put32(output, 0x06054b50U);
  zip_put16(output, 0);
  zip_put16(output, 0);
  zip_put16(output, static_cast<std::uint16_t>(records.size()));
  zip_put16(output, static_cast<std::uint16_t>(records.size()));
  zip_put32(output, central_size);
  zip_put32(output, central_offset);
  zip_put16(output, 0);
  return output;
}

class Metadata final : public GsiMetadataSource {
 public:
  std::optional<std::string> read_text_file(
      std::string_view path, std::size_t maximum, std::string& error) const override {
    const auto it = files.find(std::string(path));
    if (it == files.end()) { error = "not found"; return std::nullopt; }
    if (it->second.size() > maximum) { error = "too large"; return std::nullopt; }
    return it->second;
  }
  std::map<std::string, std::string> files;
};

std::string sha256(const std::vector<std::uint8_t>& bytes) {
  Sha256 digest;
  digest.update(bytes);
  return digest.finish();
}

std::shared_ptr<const GsiImportPlan> make_plan(
    MemoryImage& system, MemoryImage& vendor, Metadata& metadata,
    ContainerFormat format = ContainerFormat::kRawImage) {
  metadata.files["/etc/vintf/compatibility_matrix.xml"] =
      "<compatibility-matrix version=\"2.0\" type=\"framework\"></compatibility-matrix>";
  metadata.files["/build.prop"] =
      "ro.build.version.release=8.1\n"
      "ro.build.version.sdk=27\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=aosp/zerodroid/arm64:8.1.0/OPM1/123:userdebug/test-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\n"
      "ro.treble.enabled=false\n";
  GsiImportPlanRequest request;
  request.partitions = {
      {"system", &system, GuestFilesystemType::kExt4},
      {"vendor", &vendor, GuestFilesystemType::kExt4}};
  request.partition_policy.required_partitions = {"system", "vendor"};
  request.metadata_sources.system = &metadata;
  request.distribution = Distribution::kAosp;
  request.container_format = format;
  request.system_sha256 = sha256(system.bytes);
  request.partition_sha256["vendor"] = sha256(vendor.bytes);
  const auto result = GsiImportPlanBuilder{}.build(request);
  if (!result.success) {
    for (const auto& error : result.errors) std::cerr << error << std::endl;
  }
  assert(result.success);
  assert(result.plan->partition_digests().size() == 2);
  return result.plan;
}

class Transaction final : public GsiPartitionSetWriteTransaction {
 public:
  explicit Transaction(bool& committed, bool& rolled_back,
                       std::map<std::string, std::vector<std::uint8_t>>& published,
                       bool fail_write = false, bool fail_commit = false)
      : committed_(committed), rolled_back_(rolled_back),
        published_(published), fail_write_(fail_write),
        fail_commit_(fail_commit) {}
  bool write_partition(std::string_view name,
                       std::span<const std::uint8_t> bytes,
                       std::string& error) override {
    if (fail_write_ && name == "vendor") { error = "injected write failure"; return false; }
    auto& output = staged[std::string(name)];
    output.insert(output.end(), bytes.begin(), bytes.end());
    return true;
  }
  bool commit_set(std::string& error) override {
    if (fail_commit_) { error = "injected set commit failure"; return false; }
    published_ = staged;
    committed_ = true;
    return true;
  }
  void rollback_set() noexcept override { rolled_back_ = true; staged.clear(); }
  std::map<std::string, std::vector<std::uint8_t>> staged;
 private:
  bool& committed_;
  bool& rolled_back_;
  std::map<std::string, std::vector<std::uint8_t>>& published_;
  bool fail_write_;
  bool fail_commit_;
};

class Storage final : public GsiPartitionSetImportStorage {
 public:
  std::unique_ptr<GsiPartitionSetWriteTransaction> begin_partition_set(
      const std::vector<GsiPartitionSetTransactionDescriptor>& descriptors,
      std::string&) override {
    ++begin_count;
    received = descriptors;
    auto transaction = std::make_unique<Transaction>(committed, rolled_back,
                                                       published, fail_vendor_write,
                                                       fail_commit);
    return transaction;
  }
  bool committed = false;
  bool rolled_back = false;
  bool fail_vendor_write = false;
  bool fail_commit = false;
  int begin_count = 0;
  std::vector<GsiPartitionSetTransactionDescriptor> received;
  std::map<std::string, std::vector<std::uint8_t>> published;
};

std::vector<GsiPartitionImportInput> inputs(MemoryImage& system,
                                            MemoryImage& vendor) {
  return {{"system", &system}, {"vendor", &vendor}};
}

void test_atomic_partition_set_commits_once() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage);
  assert(result.success && result.imported_partitions == 2);
  assert(result.imported_bytes == system.size() + vendor.size());
  assert(storage.begin_count == 1 && storage.committed && !storage.rolled_back);
  assert(storage.received.size() == 2);
  assert(storage.published["system"] == system.bytes);
  assert(storage.published["vendor"] == vendor.bytes);
}

void test_zip_import_commits_all_partitions_atomically() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata,
                              ContainerFormat::kZipArchive);
  auto zip_source = std::make_shared<MemoryZipSource>(make_zip_members({
      {"system.img", &system.bytes},
      {"vendor.img", &vendor.bytes}}));
  const auto parsed = ZipArchive::open(zip_source);
  assert(parsed.ok());

  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute_zip(
      plan, *parsed.archive, nullptr, storage);
  assert(result.success && result.imported_partitions == 2);
  assert(result.imported_bytes == system.size() + vendor.size());
  assert(storage.begin_count == 1 && storage.committed && !storage.rolled_back);
  assert(storage.published["system"] == system.bytes);
  assert(storage.published["vendor"] == vendor.bytes);
}

void test_zip_valid_archive_imports_all_partitions() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata,
                              ContainerFormat::kZipArchive);
  auto zip_bytes = make_zip_members({
      {"system.img", &system.bytes},
      {"vendor.img", &vendor.bytes}});
  const auto parsed = ZipArchive::open(
      std::make_shared<MemoryZipSource>(std::move(zip_bytes)));
  assert(parsed.ok());
  Storage storage;
  const auto* vendor_entry = parsed.archive->find_partition_image("vendor");
  assert(vendor_entry != nullptr);
  const auto result = GsiPartitionImportExecution{}.execute_zip(
      plan, *parsed.archive, nullptr, storage);
  assert(result.success && storage.committed);
}

void test_zip_crc_failure_rolls_back_whole_partition_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata,
                              ContainerFormat::kZipArchive);
  auto zip_bytes = make_zip_members({
      {"system.img", &system.bytes},
      {"vendor.img", &vendor.bytes}});
  const std::size_t vendor_payload_offset =
      30U + std::string("system.img").size() + system.bytes.size() +
      30U + std::string("vendor.img").size();
  assert(vendor_payload_offset < zip_bytes.size());
  zip_bytes[vendor_payload_offset] ^= 0x01U;
  const auto parsed = ZipArchive::open(
      std::make_shared<MemoryZipSource>(std::move(zip_bytes)));
  assert(parsed.ok());
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute_zip(
      plan, *parsed.archive, nullptr, storage);
  assert(!result.success && !storage.committed && storage.rolled_back);
}

void test_sparse_import_expands_and_commits_all_partitions_atomically() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata,
                              ContainerFormat::kAndroidSparseImage);
  MemoryGuestSource sparse_system(make_sparse_image(system.bytes));
  MemoryGuestSource sparse_vendor(make_sparse_image(vendor.bytes));
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute_sparse(
      plan, {{"system", &sparse_system}, {"vendor", &sparse_vendor}}, storage);
  assert(result.success && result.imported_partitions == 2);
  assert(result.imported_bytes == system.size() + vendor.size());
  assert(storage.begin_count == 1 && storage.committed && !storage.rolled_back);
  assert(storage.published["system"] == system.bytes);
  assert(storage.published["vendor"] == vendor.bytes);
}

void test_sparse_crc_failure_rolls_back_whole_partition_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata,
                              ContainerFormat::kAndroidSparseImage);
  auto sparse_vendor_bytes = make_sparse_image(vendor.bytes);
  sparse_vendor_bytes.back() ^= 0x01U;
  MemoryGuestSource sparse_system(make_sparse_image(system.bytes));
  MemoryGuestSource sparse_vendor(std::move(sparse_vendor_bytes));
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute_sparse(
      plan, {{"system", &sparse_system}, {"vendor", &sparse_vendor}}, storage);
  assert(!result.success && !storage.committed && storage.rolled_back);
}

void test_any_partition_write_failure_rolls_back_whole_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  Storage storage;
  storage.fail_vendor_write = true;
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage);
  assert(!result.success && !storage.committed && storage.rolled_back);
}

void test_digest_mismatch_rolls_back_whole_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  vendor.bytes[4096] ^= 0x7f;
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage);
  assert(!result.success && !storage.committed && storage.rolled_back);
}

void test_atomic_commit_failure_rolls_back_whole_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  Storage storage;
  storage.fail_commit = true;
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage);
  assert(!result.success && !storage.committed && storage.rolled_back);
  assert(storage.published.empty());
}

void test_cancellation_rolls_back_whole_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  Storage storage;
  std::atomic_bool cancelled{false};
  GsiPartitionImportOptions options;
  options.cancellation = &cancelled;
  options.on_progress = [&cancelled](const GsiPartitionImportProgress& progress) {
    if (progress.phase == GsiPartitionImportPhase::kImporting &&
        progress.completed_bytes > 0)
      cancelled.store(true, std::memory_order_relaxed);
  };
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage, options);
  assert(!result.success && result.cancelled && storage.rolled_back);
}

void test_callback_exception_rolls_back_whole_set() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  Storage storage;
  GsiPartitionImportOptions options;
  options.on_progress = [](const GsiPartitionImportProgress& progress) {
    if (progress.phase == GsiPartitionImportPhase::kImporting)
      throw std::runtime_error("observer failed");
  };
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage, options);
  assert(!result.success && storage.rolled_back && !storage.committed);
}

void test_rejects_non_raw_container_before_transaction() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata,
                              ContainerFormat::kZipArchive);
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, inputs(system, vendor), storage);
  assert(!result.success && storage.begin_count == 0);
}

void test_rejects_missing_partition_before_transaction() {
  MemoryImage system(0x11), vendor(0x22);
  Metadata metadata;
  const auto plan = make_plan(system, vendor, metadata);
  Storage storage;
  const auto result = GsiPartitionImportExecution{}.execute(
      plan, {{"system", &system}}, storage);
  assert(!result.success && storage.begin_count == 0);
}

}  // namespace

int main() {
  test_atomic_partition_set_commits_once();
  test_zip_import_commits_all_partitions_atomically();
  test_zip_valid_archive_imports_all_partitions();
  test_zip_crc_failure_rolls_back_whole_partition_set();
  test_sparse_import_expands_and_commits_all_partitions_atomically();
  test_sparse_crc_failure_rolls_back_whole_partition_set();
  test_any_partition_write_failure_rolls_back_whole_set();
  test_digest_mismatch_rolls_back_whole_set();
  test_cancellation_rolls_back_whole_set();
  test_atomic_commit_failure_rolls_back_whole_set();
  test_callback_exception_rolls_back_whole_set();
  test_rejects_missing_partition_before_transaction();
  test_rejects_non_raw_container_before_transaction();
  return 0;
}
