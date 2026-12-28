// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/partitioned_vintf_compatibility.h"

#include <cassert>
#include <string>
#include <utility>

namespace {

using namespace zerodroid::gsi;

PartitionedVintfLoadResult fixture() {
  PartitionedVintfLoadResult metadata;
  metadata.success = true;
  metadata.device_manifests.push_back(
      {VintfMetadataPartition::kVendor, VintfDocumentKind::kManifest,
       "/vendor/etc/vintf/manifest.xml",
       "<manifest version=\"2.0\" type=\"device\">"
       "<hal format=\"hidl\"><name>android.hardware.foo</name>"
       "<version>1.0</version><interface><name>IFoo</name>"
       "<instance>default</instance></interface></hal></manifest>"});
  metadata.device_manifests.push_back(
      {VintfMetadataPartition::kOdm, VintfDocumentKind::kManifest,
       "/odm/etc/vintf/manifest.xml",
       "<manifest version=\"2.0\" type=\"device\">"
       "<hal format=\"hidl\"><name>android.hardware.foo</name>"
       "<version>1.1</version><interface><name>IFoo</name>"
       "<instance>secondary</instance></interface></hal></manifest>"});
  metadata.framework_documents.push_back(
      {VintfMetadataPartition::kSystem,
       VintfDocumentKind::kCompatibilityMatrix,
       "/system/etc/vintf/compatibility_matrix.xml",
       "<compatibility-matrix version=\"2.0\" type=\"framework\">"
       "<hal format=\"hidl\"><name>android.hardware.foo</name>"
       "<version>1.1</version><interface><name>IFoo</name>"
       "<instance>secondary</instance></interface></hal>"
       "</compatibility-matrix>"});
  return metadata;
}

void test_merges_vendor_and_odm_then_matches_matrix() {
  const auto report = PartitionedVintfCompatibility{}.evaluate(fixture());
  assert(report.evaluated);
  assert(report.compatible);
  assert(report.combined_device_manifest.hals.size() == 1);
  assert(report.combined_device_manifest.hals.front().versions.size() == 2);
  assert(report.matrix_reports.size() == 1);
  assert(report.matrix_reports.front().compatibility.matched_hal_count == 1);
}

void test_conflicting_formats_fail_closed() {
  auto metadata = fixture();
  metadata.device_manifests.back().contents =
      "<manifest version=\"2.0\" type=\"device\">"
      "<hal format=\"aidl\"><name>android.hardware.foo</name>"
      "<version>2</version><interface><name>IFoo</name>"
      "<instance>secondary</instance></interface></hal></manifest>";
  const auto report = PartitionedVintfCompatibility{}.evaluate(metadata);
  assert(!report.evaluated);
  assert(!report.errors.empty());
}

void test_missing_framework_matrix_is_not_compatible() {
  auto metadata = fixture();
  metadata.framework_documents.clear();
  const auto report = PartitionedVintfCompatibility{}.evaluate(metadata);
  assert(!report.evaluated);
  assert(!report.compatible);
}

void test_optional_matrix_requirement_is_non_blocking() {
  auto metadata = fixture();
  metadata.framework_documents.front().contents =
      "<compatibility-matrix version=\"2.0\" type=\"framework\">"
      "<hal format=\"hidl\" optional=\"true\">"
      "<name>android.hardware.missing</name><version>1.0</version>"
      "<interface><name>IMissing</name><instance>default</instance>"
      "</interface></hal></compatibility-matrix>";
  const auto report = PartitionedVintfCompatibility{}.evaluate(metadata);
  assert(report.evaluated);
  assert(report.compatible);
  assert(!report.matrix_reports.front().compatibility.issues.empty());
  assert(!report.matrix_reports.front().compatibility.issues.front().blocking);
}

}  // namespace

int main() {
  test_merges_vendor_and_odm_then_matches_matrix();
  test_conflicting_formats_fail_closed();
  test_missing_framework_matrix_is_not_compatible();
  test_optional_matrix_requirement_is_non_blocking();
  return 0;
}
