// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_sparse_import_execution.h"
#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <map>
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
  MemoryImage() : bytes(16384, 0) {
    put32(1028, 4); put32(1048, 2); put16(1080, 0xEF53);
  }
  std::uint64_t size() const noexcept override { return bytes.size(); }
  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > bytes.size() || length > bytes.size() - offset) {
      error = "out of range"; return false;
    }
    std::copy_n(bytes.data() + static_cast<std::size_t>(offset), length,
                static_cast<std::uint8_t*>(destination));
    return true;
  }
  void put16(std::size_t o, std::uint16_t v) {
    bytes[o] = static_cast<std::uint8_t>(v);
    bytes[o + 1] = static_cast<std::uint8_t>(v >> 8U);
  }
  void put32(std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) bytes[o + i] = static_cast<std::uint8_t>(v >> (i * 8U));
  }
  std::vector<std::uint8_t> bytes;
};

class Metadata final : public GsiMetadataSource {
 public:
  std::optional<std::string> read_text_file(std::string_view path,
      std::size_t maximum, std::string& error) const override {
    auto it = files.find(std::string(path));
    if (it == files.end()) { error = "missing"; return std::nullopt; }
    if (it->second.size() > maximum) { error = "limit"; return std::nullopt; }
    return it->second;
  }
  std::map<std::string, std::string> files;
};

class Source final : public GuestImageSource {
 public:
  explicit Source(std::vector<std::uint8_t> data) : data_(std::move(data)) {}
  std::uint64_t size() const noexcept override { return data_.size(); }
  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > data_.size() || length > data_.size() - offset) {
      error = "out of range"; return false;
    }
    std::copy_n(data_.data() + static_cast<std::size_t>(offset), length,
                static_cast<std::uint8_t*>(destination));
    return true;
  }
 private:
  std::vector<std::uint8_t> data_;
};

class Transaction final : public GsiImageWriteTransaction {
 public:
  Transaction(bool& commit, bool& rollback) : commit_(commit), rollback_(rollback) {}
  bool write(std::span<const std::uint8_t> bytes) override {
    output.insert(output.end(), bytes.begin(), bytes.end()); return true;
  }
  bool commit(std::string&) override { commit_ = true; return true; }
  void rollback() noexcept override { rollback_ = true; output.clear(); }
  std::vector<std::uint8_t> output;
 private:
  bool& commit_; bool& rollback_;
};

class Storage final : public GsiImportStorage {
 public:
  std::unique_ptr<GsiImageWriteTransaction> begin_system_image(std::string&) override {
    ++begins; return std::make_unique<Transaction>(committed, rolled_back);
  }
  bool committed = false; bool rolled_back = false; int begins = 0;
};

void put16(std::vector<std::uint8_t>& b, std::uint16_t v) {
  b.push_back(static_cast<std::uint8_t>(v)); b.push_back(static_cast<std::uint8_t>(v >> 8U));
}
void put32(std::vector<std::uint8_t>& b, std::uint32_t v) {
  for (unsigned s = 0; s < 32; s += 8) b.push_back(static_cast<std::uint8_t>(v >> s));
}
std::uint32_t crc32(std::span<const std::uint8_t> b) {
  std::uint32_t c = 0xffffffffU;
  for (auto v : b) { c ^= v; for (int i = 0; i < 8; ++i) c = (c >> 1U) ^ (0xedb88320U & (0U - (c & 1U))); }
  return ~c;
}
std::vector<std::uint8_t> sparse(const std::vector<std::uint8_t>& raw) {
  const auto crc = crc32(raw);
  std::vector<std::uint8_t> b;
  put32(b, 0xed26ff3aU); put16(b, 1); put16(b, 0); put16(b, 28); put16(b, 12);
  put32(b, 4096); put32(b, 4); put32(b, 1); put32(b, crc);
  put16(b, 0xcac1); put16(b, 0); put32(b, 4); put32(b, 12 + static_cast<std::uint32_t>(raw.size()));
  b.insert(b.end(), raw.begin(), raw.end());
  return b;
}
std::shared_ptr<const GsiImportPlan> plan_for(MemoryImage& image, Metadata& metadata,
                                                const std::string& digest) {
  metadata.files["/etc/vintf/compatibility_matrix.xml"] =
      "<compatibility-matrix version=\"2.0\" type=\"framework\"></compatibility-matrix>";
  metadata.files["/build.prop"] =
      "ro.build.version.release=8.1\nro.build.version.sdk=27\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=aosp/zerodroid/arm64:8.1.0/OPM1/123:userdebug/test-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\nro.treble.enabled=false\n";
  GsiImportPlanRequest request;
  request.partitions = {{"system", &image, GuestFilesystemType::kExt4}};
  request.metadata_sources.system = &metadata;
  request.distribution = Distribution::kAosp;
  request.container_format = ContainerFormat::kAndroidSparseImage;
  request.system_sha256 = digest;
  auto built = GsiImportPlanBuilder{}.build(request);
  assert(built.success);
  return built.plan;
}
std::string digest_of(const std::vector<std::uint8_t>& bytes) {
  Sha256 sha; sha.update(bytes); return sha.finish();
}
std::vector<std::uint8_t> image_bytes() {
  MemoryImage image;
  return image.bytes;
}

void test_sparse_import_commits_verified_expanded_image() {
  auto raw = image_bytes();
  MemoryImage image; Metadata metadata;
  auto plan = plan_for(image, metadata, digest_of(raw));
  Source source(sparse(raw)); Storage storage;
  auto result = GsiSparseImportExecution{}.execute(plan, source, storage);
  assert(result.success && result.imported_bytes == raw.size());
  assert(result.sha256 == digest_of(raw));
  assert(storage.committed && !storage.rolled_back && storage.begins == 1);
}
void test_digest_mismatch_rolls_back() {
  auto raw = image_bytes();
  MemoryImage image; Metadata metadata;
  auto plan = plan_for(image, metadata, std::string(64, '0'));
  Source source(sparse(raw)); Storage storage;
  auto result = GsiSparseImportExecution{}.execute(plan, source, storage);
  assert(!result.success && result.final_phase == GsiSparseImportPhase::kFailed);
  assert(!storage.committed && storage.rolled_back);
}
void test_sparse_crc_failure_rolls_back() {
  auto raw = image_bytes();
  MemoryImage image; Metadata metadata;
  auto plan = plan_for(image, metadata, digest_of(raw));
  auto encoded = sparse(raw); encoded[24] ^= 1;
  Source source(std::move(encoded)); Storage storage;
  auto result = GsiSparseImportExecution{}.execute(plan, source, storage);
  assert(!result.success && storage.rolled_back && !storage.committed);
}
void test_progress_callback_exception_rolls_back() {
  auto raw = image_bytes();
  MemoryImage image; Metadata metadata;
  auto plan = plan_for(image, metadata, digest_of(raw));
  Source source(sparse(raw)); Storage storage;
  GsiSparseImportOptions options;
  options.on_progress = [](const auto& progress) {
    if (progress.phase == GsiSparseImportPhase::kExpanding)
      throw std::runtime_error("observer failure");
  };
  const auto result = GsiSparseImportExecution{}.execute(
      plan, source, storage, options);
  assert(!result.success && result.final_phase == GsiSparseImportPhase::kFailed);
  assert(!storage.committed && storage.rolled_back);
}

void test_cancellation_rolls_back() {
  auto raw = image_bytes();
  MemoryImage image; Metadata metadata;
  auto plan = plan_for(image, metadata, digest_of(raw));
  Source source(sparse(raw)); Storage storage;
  std::atomic_bool cancel{false};
  GsiSparseImportOptions options; options.cancellation = &cancel;
  options.on_progress = [&cancel](const auto& p) {
    if (p.phase == GsiSparseImportPhase::kExpanding && p.completed_bytes > 0)
      cancel.store(true, std::memory_order_relaxed);
  };
  auto result = GsiSparseImportExecution{}.execute(plan, source, storage, options);
  assert(!result.success && result.cancelled && storage.rolled_back);
}
}  // namespace

int main() {
  test_sparse_import_commits_verified_expanded_image();
  test_digest_mismatch_rolls_back();
  test_sparse_crc_failure_rolls_back();
  test_cancellation_rolls_back();
  test_progress_callback_exception_rolls_back();
  return 0;
}
