// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/partitioned_gsi_metadata_source.h"

#include <array>

namespace zerodroid::gsi {
namespace {

struct Route {
  std::string_view prefix;
  GsiMetadataPartition partition;
};

constexpr std::array<Route, 5> kRoutes{{
    {"/system_ext/", GsiMetadataPartition::kSystemExt},
    {"/system/", GsiMetadataPartition::kSystem},
    {"/product/", GsiMetadataPartition::kProduct},
    {"/vendor/", GsiMetadataPartition::kVendor},
    {"/odm/", GsiMetadataPartition::kOdm},
}};

bool valid_canonical_path(std::string_view path, std::string& error) {
  if (path.empty() || path.front() != '/') {
    error = "metadata path must be absolute";
    return false;
  }
  if (path.find('\\') != std::string_view::npos ||
      path.find('\0') != std::string_view::npos) {
    error = "metadata path contains a forbidden character";
    return false;
  }
  if (path.size() > 1 && path.back() == '/') {
    error = "metadata path must not have a trailing separator";
    return false;
  }

  std::size_t begin = 1;
  while (begin <= path.size()) {
    const std::size_t end = path.find('/', begin);
    const std::size_t length =
        (end == std::string_view::npos ? path.size() : end) - begin;
    const auto component = path.substr(begin, length);
    if (component.empty() || component == "." || component == "..") {
      error = "metadata path is not canonical";
      return false;
    }
    if (end == std::string_view::npos) break;
    begin = end + 1;
  }
  return true;
}

}  // namespace

const GsiMetadataSource* PartitionedGsiMetadataSource::partition(
    GsiMetadataPartition selected) const noexcept {
  switch (selected) {
    case GsiMetadataPartition::kSystem: return sources_.system;
    case GsiMetadataPartition::kSystemExt: return sources_.system_ext;
    case GsiMetadataPartition::kProduct: return sources_.product;
    case GsiMetadataPartition::kVendor: return sources_.vendor;
    case GsiMetadataPartition::kOdm: return sources_.odm;
  }
  return nullptr;
}

std::optional<std::string> PartitionedGsiMetadataSource::read_text_file(
    std::string_view absolute_path, std::size_t maximum_bytes,
    std::string& error) const {
  error.clear();
  if (!valid_canonical_path(absolute_path, error)) return std::nullopt;

  GsiMetadataPartition selected = GsiMetadataPartition::kSystem;
  std::string_view partition_path;
  bool matched = false;

  if (absolute_path == "/build.prop") {
    partition_path = absolute_path;
    matched = true;
  } else {
    for (const auto& route : kRoutes) {
      if (absolute_path.starts_with(route.prefix)) {
        selected = route.partition;
        partition_path = absolute_path.substr(route.prefix.size() - 1);
        matched = true;
        break;
      }
    }
  }

  if (!matched) {
    error = "metadata path does not belong to a supported GSI partition";
    return std::nullopt;
  }

  const auto* source = partition(selected);
  if (source == nullptr) {
    error = "requested GSI partition metadata source is unavailable";
    return std::nullopt;
  }

  auto content = source->read_text_file(partition_path, maximum_bytes, error);
  if (content.has_value() && content->size() > maximum_bytes) {
    error = "partition metadata source exceeded the requested read limit";
    return std::nullopt;
  }
  return content;
}

}  // namespace zerodroid::gsi
