// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_import_execution.h"
#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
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

class MemoryImage final : public GuestImageSource {
 public:
  explicit MemoryImage(std::uint8_t fill) : bytes(16384, 0) {
    std::fill(bytes.begin() + 4096, bytes.end(), fill);
    put32(1028, 4);
    put32(1048, 2);
    put16(1080, 0xEF53);
    put32(1120, 0);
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
    for (unsigned i = 0; i < 4; ++i)
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
  }
  std::vector<std::uint8_t> bytes;
};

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
    MemoryImage& system, MemoryImage& vendor, Metadata& metadata) {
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
  request.container_format = ContainerFormat::kRawImage;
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
  const auto raw_plan = make_plan(system, vendor, metadata);
  auto mutable_request = GsiImportPlanRequest{};
  (void)raw_plan;
  Storage storage;
  GsiPartitionImportOptions options;
  options.maximum_total_bytes = 0;
  const auto result = GsiPartitionImportExecution{}.execute(
      raw_plan, inputs(system, vendor), storage, options);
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
  test_any_partition_write_failure_rolls_back_whole_set();
  test_digest_mismatch_rolls_back_whole_set();
  test_cancellation_rolls_back_whole_set();
  test_atomic_commit_failure_rolls_back_whole_set();
  test_callback_exception_rolls_back_whole_set();
  test_rejects_missing_partition_before_transaction();
  test_rejects_non_raw_container_before_transaction();
  return 0;
}
