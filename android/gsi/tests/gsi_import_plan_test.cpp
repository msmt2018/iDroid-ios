// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_import_plan.h"
#include "support/memory_ext4_image.h"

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

using MemoryImage = zerodroid::gsi::test_support::MemoryExt4Image;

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

void test_uses_metadata_embedded_in_validated_image() {
  MemoryImage system;
  auto external_metadata = make_system_metadata();
  auto request = make_request(system, external_metadata);
  const auto result = GsiImportPlanBuilder{}.build(request);
  assert(result.success);
  assert(result.plan != nullptr);
  assert(result.plan->descriptor().release.api_level == 27);
  assert(result.plan->image_analysis().release.api_level == 27);
}

void test_rejects_non_arm64_system() {
  MemoryImage system(
      "ro.build.version.release=8.1\n"
      "ro.build.version.sdk=27\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=aosp/zerodroid/arm64:8.1.0/OPM1/123:userdebug/test-keys\n"
      "ro.product.cpu.abilist=armeabi-v7a\n"
      "ro.product.cpu.abi=armeabi-v7a\n"
      "ro.treble.enabled=false\n");
  auto metadata = make_system_metadata();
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
  test_uses_metadata_embedded_in_validated_image();
  test_rejects_non_arm64_system();
  test_rejects_missing_system_partition();
  test_rejects_invalid_digest();
  test_requires_digest_for_each_partition();
  test_rejects_mutable_source();
  return 0;
}
