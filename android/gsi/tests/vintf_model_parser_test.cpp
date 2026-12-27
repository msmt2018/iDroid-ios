// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/vintf_model_parser.h"

#include <cassert>
#include <string>

namespace {

using namespace zerodroid::gsi;

const std::string kDeviceManifest =
    "<manifest version=\"1.0\" type=\"device\" target-level=\"7\">"
    "<hal format=\"hidl\"><name>android.hardware.foo</name>"
    "<version>1.0</version><version>1.1</version>"
    "<interface><name>IFoo</name><instance>default</instance>"
    "<instance>secondary</instance></interface></hal></manifest>";

const std::string kFrameworkMatrix =
    "<compatibility-matrix version=\"1.0\" type=\"framework\" level=\"7\">"
    "<hal format=\"hidl\" optional=\"false\">"
    "<name>android.hardware.foo</name><version>1.1</version>"
    "<interface><name>IFoo</name><instance>default</instance>"
    "</interface></hal></compatibility-matrix>";

void test_parses_device_manifest_and_matrix() {
  const auto device = VintfModelParser().parse_device_manifest(kDeviceManifest);
  const auto matrix = VintfModelParser().parse_framework_matrix(kFrameworkMatrix);
  assert(device.valid);
  assert(matrix.valid);
  assert(device.manifest.hals.size() == 1U);
  assert(device.manifest.hals.front().versions.size() == 2U);
  assert(device.manifest.hals.front().interfaces.front().instances.size() == 2U);
  assert(matrix.matrix.hals.size() == 1U);
  assert(!matrix.matrix.hals.front().optional);
  const auto report = VintfCompatibilityChecker().check(
      device.manifest, matrix.matrix);
  assert(report.compatible);
}

void test_parses_aidl_integer_version() {
  const std::string xml =
      "<manifest version=\"2.0\" type=\"device\">"
      "<hal format=\"aidl\"><name>android.hardware.foo</name>"
      "<version>1</version><interface><name>IFoo</name>"
      "<instance>default</instance></interface></hal></manifest>";
  const auto result = VintfModelParser().parse_device_manifest(xml);
  assert(result.valid);
  assert(result.manifest.hals.front().versions.front() == (VintfVersion{1, 0}));
}

void test_aidl_requires_manifest_meta_version_two() {
  const std::string xml =
      "<manifest version=\"1.0\" type=\"device\">"
      "<hal format=\"aidl\"><name>android.hardware.foo</name>"
      "<version>1</version></hal></manifest>";
  const auto result = VintfModelParser().parse_device_manifest(xml);
  assert(!result.valid);
}

void test_aidl_requires_matrix_meta_version_two() {
  const std::string xml =
      "<compatibility-matrix version=\"1.0\" type=\"framework\">"
      "<hal format=\"aidl\"><name>android.hardware.foo</name>"
      "<version>1</version></hal></compatibility-matrix>";
  const auto result = VintfModelParser().parse_framework_matrix(xml);
  assert(!result.valid);
}

void test_optional_framework_hal_is_preserved() {
  const std::string xml =
      "<compatibility-matrix version=\"1.0\" type=\"framework\">"
      "<hal optional=\"true\"><name>android.hardware.foo</name>"
      "<version>1.0</version></hal></compatibility-matrix>";
  const auto result = VintfModelParser().parse_framework_matrix(xml);
  assert(result.valid);
  assert(result.matrix.hals.front().optional);
}

void test_rejects_version_ranges_instead_of_guessing() {
  const std::string xml =
      "<compatibility-matrix version=\"1.0\" type=\"framework\">"
      "<hal><name>android.hardware.foo</name><version>1-2</version>"
      "</hal></compatibility-matrix>";
  const auto result = VintfModelParser().parse_framework_matrix(xml);
  assert(!result.valid);
}

void test_rejects_regex_instances() {
  const std::string xml =
      "<compatibility-matrix version=\"1.0\" type=\"framework\">"
      "<hal><name>android.hardware.foo</name><version>1.0</version>"
      "<interface><name>IFoo</name><regex-instance>.*</regex-instance>"
      "</interface></hal></compatibility-matrix>";
  const auto result = VintfModelParser().parse_framework_matrix(xml);
  assert(!result.valid);
}

void test_rejects_wrong_root_type_and_duplicate_attributes() {
  const auto wrong_type = VintfModelParser().parse_device_manifest(
      "<manifest version=\"1.0\" type=\"framework\"></manifest>");
  assert(!wrong_type.valid);
  const auto duplicate = VintfModelParser().parse_device_manifest(
      "<manifest version=\"1.0\" version=\"2.0\" type=\"device\"></manifest>");
  assert(!duplicate.valid);
}

void test_rejects_unsupported_hal_format() {
  const std::string xml =
      "<manifest version=\"1.0\" type=\"device\">"
      "<hal format=\"unknown\"><name>android.hardware.foo</name>"
      "<version>1.0</version></hal></manifest>";
  const auto result = VintfModelParser().parse_device_manifest(xml);
  assert(!result.valid);
}

}  // namespace

int main() {
  test_parses_device_manifest_and_matrix();
  test_parses_aidl_integer_version();
  test_aidl_requires_manifest_meta_version_two();
  test_aidl_requires_matrix_meta_version_two();
  test_optional_framework_hal_is_preserved();
  test_rejects_version_ranges_instead_of_guessing();
  test_rejects_regex_instances();
  test_rejects_wrong_root_type_and_duplicate_attributes();
  test_rejects_unsupported_hal_format();
  return 0;
}
