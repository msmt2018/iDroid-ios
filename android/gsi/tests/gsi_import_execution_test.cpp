// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_import_execution.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using namespace zerodroid::gsi;

class MemoryImage final : public GuestImageSource {
 public:
  MemoryImage() : bytes(16384, 0) {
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
    for (unsigned i = 0; i < 4; ++i) {
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    }
  }
  std::vector<std::uint8_t> bytes;
};

class MemoryMetadata final : public GsiMetadataSource {
 public:
  std::optional<std::string> read_text_file(
      std::string_view path, std::size_t maximum_bytes,
      std::string& error) const override {
    const auto found = files.find(std::string(path));
    if (found == files.end()) {
      error = "not found";
      return std::nullopt;
    }
    if (found->second.size() > maximum_bytes) {
      error = "exceeds limit";
      return std::nullopt;
    }
    return found->second;
  }
  std::map<std::string, std::string> files;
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

class MemoryTransaction final : public GsiImageWriteTransaction {
 public:
  explicit MemoryTransaction(bool& committed, bool& rolled_back)
      : committed_(committed), rolled_back_(rolled_back) {}
  bool write(std::span<const std::uint8_t> bytes) override {
    output.insert(output.end(), bytes.begin(), bytes.end());
    return true;
  }
  bool commit(std::string&) override {
    committed_ = true;
    return true;
  }
  void rollback() noexcept override {
    rolled_back_ = true;
    output.clear();
  }
  std::vector<std::uint8_t> output;
 private:
  bool& committed_;
  bool& rolled_back_;
};

class MemoryStorage final : public GsiImportStorage {
 public:
  std::unique_ptr<GsiImageWriteTransaction> begin_system_image(
      std::string&) override {
    ++begin_count;
    return std::make_unique<MemoryTransaction>(committed, rolled_back);
  }
  bool committed = false;
  bool rolled_back = false;
  int begin_count = 0;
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
std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xffffffffU;
  for (const std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return crc ^ 0xffffffffU;
}
std::vector<std::uint8_t> make_zip(const std::vector<std::uint8_t>& payload) {
  const std::string name = "system.img";
  const std::uint32_t crc = crc32(payload);
  std::vector<std::uint8_t> bytes;
  put32(bytes, 0x04034b50U); put16(bytes, 20); put16(bytes, 0);
  put16(bytes, 0); put16(bytes, 0); put16(bytes, 0);
  put32(bytes, crc); put32(bytes, static_cast<std::uint32_t>(payload.size()));
  put32(bytes, static_cast<std::uint32_t>(payload.size()));
  put16(bytes, static_cast<std::uint16_t>(name.size())); put16(bytes, 0);
  bytes.insert(bytes.end(), name.begin(), name.end());
  bytes.insert(bytes.end(), payload.begin(), payload.end());
  const auto central_offset = static_cast<std::uint32_t>(bytes.size());
  put32(bytes, 0x02014b50U); put16(bytes, 0x0314); put16(bytes, 20);
  put16(bytes, 0); put16(bytes, 0); put16(bytes, 0); put16(bytes, 0);
  put32(bytes, crc); put32(bytes, static_cast<std::uint32_t>(payload.size()));
  put32(bytes, static_cast<std::uint32_t>(payload.size()));
  put16(bytes, static_cast<std::uint16_t>(name.size()));
  put16(bytes, 0); put16(bytes, 0); put16(bytes, 0); put16(bytes, 0);
  put32(bytes, 0100644U << 16U); put32(bytes, 0);
  bytes.insert(bytes.end(), name.begin(), name.end());
  const auto central_size =
      static_cast<std::uint32_t>(bytes.size()) - central_offset;
  put32(bytes, 0x06054b50U); put16(bytes, 0); put16(bytes, 0);
  put16(bytes, 1); put16(bytes, 1); put32(bytes, central_size);
  put32(bytes, central_offset); put16(bytes, 0);
  return bytes;
}

std::shared_ptr<const GsiImportPlan> make_plan(MemoryImage& system,
                                               MemoryMetadata& metadata) {
  metadata.files["/build.prop"] =
      "ro.build.version.release=8.1\n"
      "ro.build.version.sdk=27\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=aosp/zerodroid/arm64:8.1.0/OPM1/123:userdebug/test-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\n"
      "ro.treble.enabled=false\n";
  metadata.files["/etc/vintf/manifest.xml"] =
      "<manifest version=\"1.0\"></manifest>";
  GsiImportPlanRequest request;
  request.partitions = {{"system", &system, GuestFilesystemType::kExt4}};
  request.metadata_sources.system = &metadata;
  request.distribution = Distribution::kAosp;
  request.container_format = ContainerFormat::kZipArchive;
  request.system_sha256 = "01297f5b521f6a39dfa036ae084595686cc214091976db4a4831daf3e7273fe8";
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(result.success);
  return result.plan;
}

void test_success_commits_and_reports_progress() {
  MemoryImage system;
  MemoryMetadata metadata;
  const auto plan = make_plan(system, metadata);
  auto source = std::make_shared<MemoryZipSource>(make_zip(system.bytes));
  MemoryStorage storage;
  std::vector<GsiImportProgress> progress;
  GsiImportExecutionOptions options;
  options.on_progress = [&progress](const GsiImportProgress& item) {
    progress.push_back(item);
  };
  const auto result =
      GsiImportExecution{}.execute(plan, source, storage, options);
  assert(result.success);
  assert(result.final_phase == GsiImportExecutionPhase::kCompleted);
  assert(result.imported_bytes == system.bytes.size());
  assert(storage.committed);
  assert(!storage.rolled_back);
  assert(storage.begin_count == 1);
  assert(!progress.empty());
  assert(progress.back().phase == GsiImportExecutionPhase::kCompleted);
}

void test_cancellation_rolls_back_before_commit() {
  MemoryImage system;
  MemoryMetadata metadata;
  const auto plan = make_plan(system, metadata);
  auto source = std::make_shared<MemoryZipSource>(make_zip(system.bytes));
  MemoryStorage storage;
  std::atomic_bool cancellation{false};
  GsiImportExecutionOptions options;
  options.cancellation = &cancellation;
  options.on_progress = [&cancellation](const GsiImportProgress& item) {
    if (item.phase == GsiImportExecutionPhase::kExtracting &&
        item.completed_bytes > 0) {
      cancellation.store(true, std::memory_order_relaxed);
    }
  };
  const auto result =
      GsiImportExecution{}.execute(plan, source, storage, options);
  assert(!result.success);
  assert(result.cancelled);
  assert(result.final_phase == GsiImportExecutionPhase::kCancelled);
  assert(!storage.committed);
  assert(storage.rolled_back);
}

void test_digest_mismatch_rolls_back_transaction() {
  MemoryImage system;
  MemoryMetadata metadata;
  auto plan = make_plan(system, metadata);
  auto source_bytes = system.bytes;
  source_bytes[4096] = 0x5a;
  auto source = std::make_shared<MemoryZipSource>(make_zip(source_bytes));
  MemoryStorage storage;
  const auto result =
      GsiImportExecution{}.execute(plan, source, storage);
  assert(!result.success);
  assert(result.final_phase == GsiImportExecutionPhase::kFailed);
  assert(!storage.committed);
  assert(storage.rolled_back);
}

void test_progress_callback_exception_rolls_back() {
  MemoryImage system;
  MemoryMetadata metadata;
  const auto plan = make_plan(system, metadata);
  auto source = std::make_shared<MemoryZipSource>(make_zip(system.bytes));
  MemoryStorage storage;
  GsiImportExecutionOptions options;
  options.on_progress = [](const GsiImportProgress& progress) {
    if (progress.phase == GsiImportExecutionPhase::kExtracting)
      throw std::runtime_error("observer failure");
  };
  const auto result =
      GsiImportExecution{}.execute(plan, source, storage, options);
  assert(!result.success);
  assert(result.final_phase == GsiImportExecutionPhase::kFailed);
  assert(!storage.committed && storage.rolled_back);
}

void test_invalid_plan_does_not_start_transaction() {
  MemoryStorage storage;
  const auto result = GsiImportExecution{}.execute(
      nullptr, std::make_shared<MemoryZipSource>(std::vector<std::uint8_t>{}),
      storage);
  assert(!result.success);
  assert(storage.begin_count == 0);
}

void test_container_format_mismatch_does_not_start_transaction() {
  MemoryImage system;
  MemoryMetadata metadata;
  const auto plan = make_plan(system, metadata);
  auto source = std::make_shared<MemoryZipSource>(make_zip(system.bytes));
  MemoryStorage storage;
  GsiImportExecutionOptions options;
  options.maximum_image_bytes = 1024;
  const auto result =
      GsiImportExecution{}.execute(plan, source, storage, options);
  assert(!result.success);
  assert(storage.begin_count == 0);
}

}  // namespace

int main() {
  test_success_commits_and_reports_progress();
  test_cancellation_rolls_back_before_commit();
  test_digest_mismatch_rolls_back_transaction();
  test_invalid_plan_does_not_start_transaction();
  test_progress_callback_exception_rolls_back();
  test_container_format_mismatch_does_not_start_transaction();
  return 0;
}
