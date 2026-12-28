// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_image_analyzer.h"

#include <cassert>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace {

class MemoryMetadata final : public zerodroid::gsi::GsiMetadataSource {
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

MemoryMetadata valid_image() {
  MemoryMetadata source;
  source.files["/system/build.prop"] =
      "ro.build.version.release=14\n"
      "ro.build.version.sdk=34\n"
      "ro.build.version.codename=REL\n"
      "ro.build.fingerprint=google/panther/panther:14/UP1A.231005.007/123456:user/release-keys\n"
      "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a\n"
      "ro.product.cpu.abi=arm64-v8a\n"
      "ro.treble.enabled=true\n";
  source.files["/system/etc/vintf/manifest.xml"] =
      "<?xml version=\"1.0\"?>\n<manifest version=\"1.0\"></manifest>";
  return source;
}

void test_extracts_android_api_release_and_arm64() {
  auto source = valid_image();
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto result = analyzer.analyze(source);
  assert(result.errors.empty());
  assert(result.has_build_properties);
  assert(result.release.major == 14);
  assert(result.release.api_level == 34);
  assert(result.architecture == zerodroid::gsi::CpuArchitecture::kArm64);
  assert(result.has_framework_vintf_metadata);
  assert(result.treble_enabled);
  assert(result.gsi_compatibility_indicated);
  assert(result.usable_for_descriptor_validation());
}

void test_does_not_infer_api_level_from_release() {
  auto source = valid_image();
  source.files["/system/build.prop"].replace(
      source.files["/system/build.prop"].find("ro.build.version.sdk=34"),
      std::string("ro.build.version.sdk=34").size(),
      "ro.build.version.sdk=not-a-number");
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto result = analyzer.analyze(source);
  assert(!result.errors.empty());
  assert(!result.release.api_level.has_value());
}

void test_rejects_conflicting_duplicate_properties() {
  auto source = valid_image();
  source.files["/system/build.prop"] += "ro.build.version.sdk=35\n";
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto result = analyzer.analyze(source);
  assert(!result.errors.empty());
}

void test_requires_arm64_evidence() {
  auto source = valid_image();
  auto& properties = source.files["/system/build.prop"];
  const std::string old_abi = "ro.product.cpu.abilist=arm64-v8a,armeabi-v7a";
  properties.replace(properties.find(old_abi), old_abi.size(),
                     "ro.product.cpu.abilist=armeabi-v7a");
  const std::string old_primary = "ro.product.cpu.abi=arm64-v8a";
  properties.replace(properties.find(old_primary), old_primary.size(),
                     "ro.product.cpu.abi=armeabi-v7a");
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto result = analyzer.analyze(source);
  assert(result.architecture == zerodroid::gsi::CpuArchitecture::kArm32);
  assert(!result.usable_for_descriptor_validation());
}

void test_rejects_vintf_external_entity_declarations() {
  auto source = valid_image();
  source.files["/system/etc/vintf/manifest.xml"] =
      "<!DOCTYPE manifest [<!ENTITY x SYSTEM \"file:///etc/passwd\">]>"
      "<manifest>&x;</manifest>";
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto result = analyzer.analyze(source);
  assert(!result.has_framework_vintf_metadata);
  assert(!result.errors.empty());
}


void test_accepts_framework_vintf_in_system_ext_or_product() {
  auto source = valid_image();
  source.files.erase("/system/etc/vintf/manifest.xml");
  source.files["/system_ext/etc/vintf/compatibility_matrix.xml"] =
      "<?xml version=\\"1.0\\"?>"
      "<compatibility-matrix version=\\"1.0\\"></compatibility-matrix>";
  const zerodroid::gsi::GsiImageAnalyzer analyzer;
  const auto result = analyzer.analyze(source);
  assert(result.errors.empty());
  assert(result.has_framework_vintf_metadata);
}

void test_build_prop_size_limit_is_enforced() {
  auto source = valid_image();
  zerodroid::gsi::GsiImageAnalyzerOptions options;
  options.maximum_build_prop_bytes = 8;
  const zerodroid::gsi::GsiImageAnalyzer analyzer(options);
  const auto result = analyzer.analyze(source);
  assert(!result.errors.empty());
}

}  // namespace

int main() {
  test_extracts_android_api_release_and_arm64();
  test_does_not_infer_api_level_from_release();
  test_rejects_conflicting_duplicate_properties();
  test_requires_arm64_evidence();
  test_rejects_vintf_external_entity_declarations();
  test_accepts_framework_vintf_in_system_ext_or_product();
  test_build_prop_size_limit_is_enforced();
  return 0;
}
