// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_import_plan.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace zerodroid::gsi;

class MemoryImage final : public GuestImageSource {
 public:
  MemoryImage() : bytes(16384, 0) {
    put32(1024 + 4, 4);
    put32(1024 + 24, 2);
    put16(1024 + 56, 0xEF53);
    put32(1024 + 96, 0);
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
      error = "file exceeds limit";
      return std::nullopt;
    }
    return found->second;
  }

  std::map<std::string, std::string> files;
};

MemoryMetadata make_system_metadata() {
  MemoryMetadata source;
  source.files["/build.prop"] =
      "ro.build.version.release=14\n"
      "ro.build.version.sdk=34\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=google/panther/panther:14/UP1A.231005.007/123456:user/release-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\n"
      "ro.treble.enabled=true\n";
  source.files["/etc/vintf/compatibility_matrix.xml"] =
      "<compatibility-matrix version=\"2.0\" type=\"framework\"></compatibility-matrix>";
  return source;
}

GsiImportPlanRequest make_request(MemoryImage& system,
                                  MemoryMetadata& system_metadata) {
  GsiImportPlanRequest request;
  request.partitions = {{"system", &system, GuestFilesystemType::kExt4}};
  request.metadata_sources.system = &system_metadata;
  request.distribution = Distribution::kAosp;
  request.container_format = ContainerFormat::kRawImage;
  request.system_sha256 = std::string(64, 'a');
  return request;
}

void test_builds_read_only_validated_plan() {
  MemoryImage system;
  auto metadata = make_system_metadata();
  auto request = make_request(system, metadata);
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(result.success);
  assert(result.plan != nullptr);
  assert(result.plan->descriptor().architecture == CpuArchitecture::kArm64);
  assert(result.plan->descriptor().release.api_level == 34);
  assert(result.plan->descriptor().filesystem_format == FilesystemFormat::kExt4);
  assert(result.plan->partition_report().valid);
  assert(result.plan->vintf_compatibility().evaluated);
  assert(result.plan->vintf_compatibility().compatible);
}

void test_rejects_non_arm64_system() {
  MemoryImage system;
  auto metadata = make_system_metadata();
  metadata.files["/build.prop"].replace(
      metadata.files["/build.prop"].find("arm64-v8a,armeabi-v7a"),
      std::string("arm64-v8a,armeabi-v7a").size(), "armeabi-v7a");
  metadata.files["/build.prop"].replace(
      metadata.files["/build.prop"].find("ro.product.cpu.abi=arm64-v8a"),
      std::string("ro.product.cpu.abi=arm64-v8a").size(),
      "ro.product.cpu.abi=armeabi-v7a");
  const auto result = GsiImportPlanBuilder{}.build(make_request(system, metadata));
  assert(!result.success);
  assert(!result.errors.empty());
}

void test_rejects_missing_system_partition() {
  MemoryImage vendor;
  auto metadata = make_system_metadata();
  auto request = make_request(vendor, metadata);
  request.partitions = {{"vendor", &vendor}};
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(!result.success);
  assert(!result.errors.empty());
}

void test_requires_digest_for_each_partition() {
  MemoryImage system;
  MemoryImage vendor;
  auto metadata = make_system_metadata();
  auto request = make_request(system, metadata);
  request.partitions.push_back({"vendor", &vendor, GuestFilesystemType::kExt4});
  request.partition_policy.required_partitions = {"system", "vendor"};
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(!result.success);
  assert(!result.errors.empty());
}

void test_rejects_invalid_digest() {
  MemoryImage system;
  auto metadata = make_system_metadata();
  auto request = make_request(system, metadata);
  request.system_sha256 = "not-a-digest";
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(!result.success);
  assert(!result.errors.empty());
}

void test_rejects_mutable_source() {
  MemoryImage system;
  auto metadata = make_system_metadata();
  auto request = make_request(system, metadata);
  request.source_is_read_only = false;
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(!result.success);
}

}  // namespace

int main() {
  test_builds_read_only_validated_plan();
  test_rejects_non_arm64_system();
  test_rejects_missing_system_partition();
  test_rejects_invalid_digest();
  test_requires_digest_for_each_partition();
  test_rejects_mutable_source();
  return 0;
}
