// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/partitioned_vintf_metadata.h"

#include <cassert>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace {

class MemorySource final : public zerodroid::gsi::GsiMetadataSource {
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
      error = "file exceeds read limit";
      return std::nullopt;
    }
    return found->second;
  }
  std::map<std::string, std::string> files;
};

constexpr std::string_view kManifest =
    "<manifest version=\"1.0\"></manifest>";
constexpr std::string_view kMatrix =
    "<compatibility-matrix version=\"1.0\"></compatibility-matrix>";

void test_keeps_framework_and_device_documents_separate() {
  MemorySource source;
  source.files["/system/etc/vintf/manifest.xml"] = kManifest;
  source.files["/system_ext/etc/vintf/compatibility_matrix.xml"] = kMatrix;
  source.files["/product/etc/vintf/manifest.xml"] = kManifest;
  source.files["/vendor/etc/vintf/manifest.xml"] = kManifest;
  source.files["/odm/etc/vintf/manifest.xml"] = kManifest;

  const zerodroid::gsi::PartitionedVintfMetadata loader;
  const auto result = loader.load(source);
  assert(result.success);
  assert(result.framework_documents.size() == 3);
  assert(result.device_manifests.size() == 2);
  for (const auto& document : result.framework_documents) {
    assert(document.partition !=
           zerodroid::gsi::VintfMetadataPartition::kVendor);
    assert(document.partition != zerodroid::gsi::VintfMetadataPartition::kOdm);
  }
}

void test_requires_valid_framework_metadata() {
  MemorySource source;
  source.files["/vendor/etc/vintf/manifest.xml"] = kManifest;
  const zerodroid::gsi::PartitionedVintfMetadata loader;
  const auto result = loader.load(source);
  assert(!result.success);
  assert(result.framework_documents.empty());
  assert(result.device_manifests.size() == 1);
}

void test_rejects_malformed_framework_document() {
  MemorySource source;
  source.files["/system/etc/vintf/manifest.xml"] =
      "<!DOCTYPE manifest><manifest></manifest>";
  const zerodroid::gsi::PartitionedVintfMetadata loader;
  const auto result = loader.load(source);
  assert(!result.success);
  assert(!result.errors.empty());
}

void test_enforces_document_count_limit() {
  MemorySource source;
  source.files["/system/etc/vintf/manifest.xml"] = kManifest;
  source.files["/system_ext/etc/vintf/manifest.xml"] = kManifest;
  zerodroid::gsi::PartitionedVintfMetadataLimits limits;
  limits.maximum_documents = 1;
  const zerodroid::gsi::PartitionedVintfMetadata loader(limits);
  const auto result = loader.load(source);
  assert(!result.success);
  assert(!result.errors.empty());
}

}  // namespace

int main() {
  test_keeps_framework_and_device_documents_separate();
  test_requires_valid_framework_metadata();
  test_rejects_malformed_framework_document();
  test_enforces_document_count_limit();
  return 0;
}
