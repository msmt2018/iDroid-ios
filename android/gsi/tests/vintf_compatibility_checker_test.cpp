// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/vintf_compatibility_checker.h"

#include <cassert>

namespace {

using namespace zerodroid::gsi;

VintfDeviceManifest make_device() {
  VintfDeviceManifest device;
  device.hals.push_back(VintfHalDeclaration{
      "android.hardware.foo", "hidl", {{1, 0}, {1, 1}},
      {{"IFoo", {"default", "secondary"}}}, false});
  return device;
}

VintfFrameworkMatrix make_framework() {
  VintfFrameworkMatrix matrix;
  matrix.hals.push_back(VintfFrameworkRequirement{
      "android.hardware.foo", "hidl", {{1, 1}},
      {{"IFoo", {"default"}}}, false});
  return matrix;
}

void test_compatible_hal_matches_version_and_instance() {
  const auto report =
      VintfCompatibilityChecker().check(make_device(), make_framework());
  assert(report.compatible);
  assert(report.matched_hal_count == 1);
  assert(report.issues.empty());
}

void test_missing_required_hal_blocks_compatibility() {
  VintfDeviceManifest device;
  const auto report =
      VintfCompatibilityChecker().check(device, make_framework());
  assert(!report.compatible);
  assert(report.issues.size() == 1);
  assert(report.issues.front().code == VintfIssueCode::kMissingRequiredHal);
  assert(report.issues.front().blocking);
}

void test_optional_missing_hal_is_non_blocking() {
  VintfDeviceManifest device;
  auto matrix = make_framework();
  matrix.hals.front().optional = true;
  const auto report = VintfCompatibilityChecker().check(device, matrix);
  assert(report.compatible);
  assert(report.issues.size() == 1);
  assert(!report.issues.front().blocking);
}

void test_version_and_format_mismatch_are_reported() {
  auto device = make_device();
  auto matrix = make_framework();
  device.hals.front().format = "aidl";
  matrix.hals.front().versions = {{2, 0}};
  const auto report = VintfCompatibilityChecker().check(device, matrix);
  assert(!report.compatible);
  assert(report.issues.size() == 2);
}

void test_missing_interface_and_instance_are_reported() {
  auto device = make_device();
  auto matrix = make_framework();
  matrix.hals.front().interfaces.push_back({"IBar", {"default"}});
  matrix.hals.front().interfaces.front().instances.push_back("missing");
  const auto report = VintfCompatibilityChecker().check(device, matrix);
  assert(!report.compatible);
  assert(report.issues.size() == 2);
}

void test_duplicate_device_hal_is_rejected() {
  auto device = make_device();
  device.hals.push_back(device.hals.front());
  const auto report =
      VintfCompatibilityChecker().check(device, make_framework());
  assert(!report.compatible);
  assert(report.issues.front().code == VintfIssueCode::kInvalidDeclaration);
}

void test_resource_limits_fail_closed() {
  VintfCompatibilityLimits limits;
  limits.maximum_hals = 0;
  const auto report =
      VintfCompatibilityChecker(limits).check(make_device(), make_framework());
  assert(!report.compatible);
  assert(!report.issues.empty());
}

}  // namespace

int main() {
  test_compatible_hal_matches_version_and_instance();
  test_missing_required_hal_blocks_compatibility();
  test_optional_missing_hal_is_non_blocking();
  test_version_and_format_mismatch_are_reported();
  test_missing_interface_and_instance_are_reported();
  test_duplicate_device_hal_is_rejected();
  test_resource_limits_fail_closed();
  return 0;
}
