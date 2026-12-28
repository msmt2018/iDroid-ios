// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_mount_namespace.h"

#include <cassert>
#include <string>
#include <vector>

namespace {
using namespace zerodroid::gsi;

GsiGuestMountNamespace make_namespace() {
  std::string error;
  const std::vector<GsiGuestMountedPartition> partitions = {
      {"system", "/guest/system"},
      {"vendor", "/guest/vendor"},
      {"system_ext", "/guest/system_ext"},
      {"product", "/guest/product"}};
  auto result = GsiGuestMountNamespace::create(partitions, error);
  assert(result.has_value());
  assert(error.empty());
  return std::move(*result);
}

void test_resolves_partition_roots_and_nested_paths() {
  const auto guest_namespace = make_namespace();
  std::string error;

  const auto system = guest_namespace.resolve("/system", error);
  assert(system.has_value());
  assert(system->partition_name == "system");
  assert(system->mount_point == "/guest/system");
  assert(system->relative_path.empty());

  const auto binary = guest_namespace.resolve("/system/bin/linker64", error);
  assert(binary.has_value());
  assert(binary->partition_name == "system");
  assert(binary->relative_path == "bin/linker64");

  const auto vendor = guest_namespace.resolve("/vendor/lib64", error);
  assert(vendor.has_value());
  assert(vendor->partition_name == "vendor");
  assert(vendor->mount_point == "/guest/vendor");
  assert(vendor->relative_path == "lib64");
}

void test_partition_prefix_is_not_a_partition_match() {
  const auto guest_namespace = make_namespace();
  std::string error;
  const auto result = guest_namespace.resolve("/systemish/bin/app", error);
  assert(!result.has_value());
  assert(!error.empty());
}

void test_normalizes_repeated_separators_and_dot_components() {
  const auto guest_namespace = make_namespace();
  std::string error;
  const auto result =
      guest_namespace.resolve("//system/./bin//app_process", error);
  assert(result.has_value());
  assert(result->relative_path == "bin/app_process");
}

void test_rejects_traversal_and_non_absolute_paths() {
  const auto guest_namespace = make_namespace();
  std::string error;
  assert(!guest_namespace.resolve("/system/../vendor/bin", error).has_value());
  assert(error.find("traversal") != std::string::npos);
  assert(!guest_namespace.resolve("system/bin", error).has_value());
  assert(error.find("absolute") != std::string::npos);
}

void test_rejects_unmounted_partitions() {
  const auto guest_namespace = make_namespace();
  std::string error;
  assert(!guest_namespace.resolve("/odm/etc", error).has_value());
  assert(error.find("unmounted") != std::string::npos);
}

void test_rejects_invalid_mount_descriptors() {
  std::string error;
  const std::vector<GsiGuestMountedPartition> duplicate = {
      {"system", "/guest/system"}, {"system", "/guest/system-copy"}};
  assert(!GsiGuestMountNamespace::create(duplicate, error).has_value());

  const std::vector<GsiGuestMountedPartition> traversal = {
      {"system", "/guest/../host"}};
  assert(!GsiGuestMountNamespace::create(traversal, error).has_value());

  const std::vector<GsiGuestMountedPartition> unknown = {
      {"userdata", "/guest/userdata"}};
  assert(!GsiGuestMountNamespace::create(unknown, error).has_value());

  const std::vector<GsiGuestMountedPartition> host_path = {
      {"system", "/etc"}};
  assert(!GsiGuestMountNamespace::create(host_path, error).has_value());

  const std::vector<GsiGuestMountedPartition> mismatched_root = {
      {"system", "/guest/vendor"}};
  assert(!GsiGuestMountNamespace::create(mismatched_root, error).has_value());

  const std::vector<GsiGuestMountedPartition> nested_root = {
      {"system", "/guest/system/subdir"}};
  assert(!GsiGuestMountNamespace::create(nested_root, error).has_value());
}

}  // namespace

int main() {
  test_resolves_partition_roots_and_nested_paths();
  test_partition_prefix_is_not_a_partition_match();
  test_normalizes_repeated_separators_and_dot_components();
  test_rejects_traversal_and_non_absolute_paths();
  test_rejects_unmounted_partitions();
  test_rejects_invalid_mount_descriptors();
  return 0;
}
