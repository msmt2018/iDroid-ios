// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/partitioned_gsi_metadata_source.h"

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

void test_routes_each_partition_without_cross_fallback() {
  MemorySource system;
  MemorySource system_ext;
  MemorySource product;
  MemorySource vendor;
  MemorySource odm;
  system.files["/build.prop"] = "system";
  system_ext.files["/etc/vintf/manifest.xml"] = "system_ext";
  product.files["/build.prop"] = "product";
  vendor.files["/etc/vintf/manifest.xml"] = "vendor";
  odm.files["/etc/vintf/manifest.xml"] = "odm";

  const zerodroid::gsi::PartitionedGsiMetadataSource source(
      {&system, &system_ext, &product, &vendor, &odm});
  std::string error;
  assert(source.read_text_file("/system/build.prop", 64, error) == "system");
  assert(source.read_text_file("/system_ext/etc/vintf/manifest.xml", 64,
                               error) == "system_ext");
  assert(source.read_text_file("/product/build.prop", 64, error) == "product");
  assert(source.read_text_file("/vendor/etc/vintf/manifest.xml", 64, error) ==
         "vendor");
  assert(source.read_text_file("/odm/etc/vintf/manifest.xml", 64, error) ==
         "odm");
  assert(source.read_text_file("/build.prop", 64, error) == "system");
}

void test_rejects_noncanonical_and_unknown_paths() {
  MemorySource system;
  const zerodroid::gsi::PartitionedGsiMetadataSource source({&system});
  std::string error;
  assert(!source.read_text_file("system/build.prop", 64, error).has_value());
  assert(!source.read_text_file("/system/../vendor/build.prop", 64, error)
              .has_value());
  assert(!source.read_text_file("/system//build.prop", 64, error).has_value());
  assert(!source.read_text_file("/unknown/build.prop", 64, error).has_value());
}

void test_missing_partition_does_not_fall_back_to_system() {
  MemorySource system;
  system.files["/etc/vintf/manifest.xml"] = "wrong-source";
  const zerodroid::gsi::PartitionedGsiMetadataSource source({&system});
  std::string error;
  assert(!source.read_text_file("/vendor/etc/vintf/manifest.xml", 64, error)
              .has_value());
  assert(error.find("unavailable") != std::string::npos);
}

void test_enforces_maximum_bytes() {
  MemorySource system;
  system.files["/build.prop"] = "0123456789";
  const zerodroid::gsi::PartitionedGsiMetadataSource source({&system});
  std::string error;
  assert(!source.read_text_file("/system/build.prop", 4, error).has_value());
  assert(error.find("read limit") != std::string::npos);
}

}  // namespace

int main() {
  test_routes_each_partition_without_cross_fallback();
  test_rejects_noncanonical_and_unknown_paths();
  test_missing_partition_does_not_fall_back_to_system();
  test_enforces_maximum_bytes();
  return 0;
}
