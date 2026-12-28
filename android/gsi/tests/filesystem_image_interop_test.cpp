// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/erofs_reader.h"
#include "zerodroid/gsi/ext4_reader.h"
#include "zerodroid/gsi/gsi_image_analyzer.h"
#include "zerodroid/gsi/gsi_import_plan.h"
#include "zerodroid/gsi/sha256.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <span>
#include <utility>
#include <vector>

namespace {

class FileImage final : public zerodroid::gsi::GuestImageSource {
 public:
  explicit FileImage(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
      error_ = "unable to open fixture image: " + path;
      return;
    }
    bytes_ = std::vector<std::uint8_t>(
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>());
    if (input.bad()) error_ = "failed while reading fixture image: " + path;
  }

  std::uint64_t size() const noexcept override { return bytes_.size(); }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (!error_.empty()) {
      error = error_;
      return false;
    }
    if (offset > bytes_.size() ||
        length > bytes_.size() - static_cast<std::size_t>(offset)) {
      error = "fixture image read exceeds file bounds";
      return false;
    }
    if (length != 0) {
      std::memcpy(destination, bytes_.data() + static_cast<std::size_t>(offset),
                  length);
    }
    return true;
  }

  const std::string& error() const noexcept { return error_; }
  const std::vector<std::uint8_t>& bytes() const noexcept { return bytes_; }

 private:
  std::vector<std::uint8_t> bytes_;
  std::string error_;
};

int fail(const std::string& message) {
  std::cerr << message << '\n';
  return 1;
}


int validate_import_plan(
    const FileImage& image, zerodroid::gsi::GuestFilesystemType filesystem,
    std::string_view format) {
  using namespace zerodroid::gsi;
  Sha256 digest;
  digest.update(std::span<const std::uint8_t>(image.bytes()));
  GsiImportPlanRequest request;
  request.partitions.push_back({"system", &image, filesystem});
  request.distribution = Distribution::kAosp;
  request.container_format = ContainerFormat::kRawImage;
  request.system_sha256 = digest.finish();

  const auto built = GsiImportPlanBuilder{}.build(request);
  if (!built.success || built.plan == nullptr) {
    std::string details;
    for (const auto& error : built.errors) {
      if (!details.empty()) details += "; ";
      details += error;
    }
    return fail(std::string(format) +
                " real-image import-plan construction failed: " + details);
  }
  if (built.plan->descriptor().release.api_level != 34 ||
      built.plan->partition_digests().size() != 1 ||
      !built.plan->vintf_compatibility().evaluated ||
      !built.plan->vintf_compatibility().compatible) {
    return fail(std::string(format) +
                " real-image import-plan result did not preserve validated metadata");
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    return fail("usage: filesystem_image_interop_test <ext4|erofs> <image>");
  }

  const std::string format(argv[1]);
  FileImage image(argv[2]);
  if (!image.error().empty()) return fail(image.error());

  constexpr std::size_t kMaximumBuildPropertyBytes = 64U * 1024U;
  constexpr std::size_t kMultiBlockFileSize = 20037U;
  const auto validate_multi_block_file = [](const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() != kMultiBlockFileSize) return false;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
      const auto expected = static_cast<std::uint8_t>((i * 31U + 7U) & 0xFFU);
      if (bytes[i] != expected) return false;
    }
    return true;
  };
  if (format == "ext4") {
    zerodroid::gsi::Ext4Reader reader(image);
    const auto opened = reader.open();
    if (!opened.valid) return fail("ext4 open failed: " + opened.error);
    zerodroid::gsi::Ext4MetadataSource metadata(reader);
    std::string error;
    const auto build_prop =
        metadata.read_text_file("/build.prop",
                                kMaximumBuildPropertyBytes, error);
    if (!build_prop.has_value()) {
      return fail("ext4 build.prop read failed: " + error);
    }
    if (build_prop->find("ro.build.version.sdk=34") == std::string::npos) {
      return fail("ext4 build.prop does not contain expected SDK 34");
    }
    zerodroid::gsi::GsiPartitionMetadataSources partition_sources;
    partition_sources.system = &metadata;
    const zerodroid::gsi::PartitionedGsiMetadataSource routed_metadata(
        partition_sources);
    const zerodroid::gsi::GsiImageAnalyzer analyzer;
    const auto analysis = analyzer.analyze(routed_metadata);
    if (!analysis.errors.empty() || analysis.release.api_level != 34 ||
        !analysis.gsi_compatibility_indicated) {
      return fail("ext4 GSI metadata analysis failed");
    }
    const auto multi_block = reader.read_file(
        "/etc/interop/nested/multi-block.bin", kMultiBlockFileSize);
    if (!multi_block.success ||
        !validate_multi_block_file(multi_block.bytes)) {
      return fail("ext4 multi-block nested file read/contents validation failed: " +
                  multi_block.error);
    }
    if (validate_import_plan(image, zerodroid::gsi::GuestFilesystemType::kExt4,
                             format) != 0) {
      return 1;
    }
  } else if (format == "erofs") {
    zerodroid::gsi::ErofsReader reader(image);
    const auto opened = reader.open();
    if (!opened.valid) return fail("EROFS open failed: " + opened.error);
    zerodroid::gsi::ErofsMetadataSource metadata(reader);
    std::string error;
    const auto build_prop = metadata.read_text_file(
        "/build.prop", kMaximumBuildPropertyBytes, error);
    if (!build_prop.has_value()) {
      return fail("EROFS build.prop read failed: " + error);
    }
    if (build_prop->find("ro.build.version.sdk=34") == std::string::npos) {
      return fail("EROFS build.prop does not contain expected SDK 34");
    }
    zerodroid::gsi::GsiPartitionMetadataSources partition_sources;
    partition_sources.system = &metadata;
    const zerodroid::gsi::PartitionedGsiMetadataSource routed_metadata(
        partition_sources);
    const zerodroid::gsi::GsiImageAnalyzer analyzer;
    const auto analysis = analyzer.analyze(routed_metadata);
    if (!analysis.errors.empty() || analysis.release.api_level != 34 ||
        !analysis.gsi_compatibility_indicated) {
      return fail("EROFS GSI metadata analysis failed");
    }
    const auto multi_block = reader.read_file(
        "/etc/interop/nested/multi-block.bin", kMultiBlockFileSize);
    if (!multi_block.success ||
        !validate_multi_block_file(multi_block.bytes)) {
      std::uint64_t directory_nid = reader.info().root_nid;
      for (const std::string_view component : {"system", "etc", "interop"}) {
        const auto listing = reader.read_directory(directory_nid);
        if (!listing.success) {
          std::cerr << "EROFS diagnostic directory read failed: "
                    << listing.error << '\n';
          break;
        }
        std::cerr << "EROFS diagnostic entries at " << component << ":";
        for (const auto& entry : listing.entries) {
          std::cerr << " " << entry.name;
          if (entry.name == component) directory_nid = entry.nid;
        }
        std::cerr << '\n';
      }
      return fail("EROFS multi-block nested file read/contents validation failed: " +
                  multi_block.error);
    }
    if (validate_import_plan(image, zerodroid::gsi::GuestFilesystemType::kErofs,
                             format) != 0) {
      return 1;
    }
  } else {
    return fail("unsupported filesystem format: " + format);
  }

  std::cout << format << " real-image interoperability passed\n";
  return 0;
}
