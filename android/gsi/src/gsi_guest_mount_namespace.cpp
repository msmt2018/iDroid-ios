// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_mount_namespace.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

constexpr std::array<std::string_view, 5> kAllowedPartitions = {
    "system", "vendor", "system_ext", "product", "odm"};
constexpr std::size_t kMaximumPathLength = 4096;
constexpr std::size_t kMaximumComponentLength = 255;

bool is_allowed_partition(std::string_view name) noexcept {
  return std::find(kAllowedPartitions.begin(), kAllowedPartitions.end(), name) !=
         kAllowedPartitions.end();
}

bool is_safe_mount_point(std::string_view path) noexcept {
  if (path.size() < 2 || path.front() != '/' || path.back() == '/') {
    return false;
  }
  if (path.find('\0') != std::string_view::npos ||
      path.find('\\') != std::string_view::npos) {
    return false;
  }

  std::size_t offset = 1;
  while (offset <= path.size()) {
    const auto separator = path.find('/', offset);
    const auto end = separator == std::string_view::npos ? path.size() : separator;
    const auto component = path.substr(offset, end - offset);
    if (component.empty() || component == "." || component == ".." ||
        component.size() > kMaximumComponentLength) {
      return false;
    }
    if (separator == std::string_view::npos) break;
    offset = separator + 1;
  }
  return true;
}

bool normalize_guest_path(std::string_view input, std::string& normalized,
                          std::string& error) {
  if (input.empty() || input.front() != '/') {
    error = "Guest path must be absolute";
    return false;
  }
  if (input.size() > kMaximumPathLength) {
    error = "Guest path exceeds the configured length limit";
    return false;
  }
  if (input.find('\0') != std::string_view::npos ||
      input.find('\\') != std::string_view::npos) {
    error = "Guest path contains a forbidden character";
    return false;
  }

  normalized.clear();
  normalized.reserve(input.size());
  normalized.push_back('/');

  std::size_t offset = 1;
  bool first = true;
  while (offset <= input.size()) {
    const auto separator = input.find('/', offset);
    const auto end = separator == std::string_view::npos ? input.size() : separator;
    const auto component = input.substr(offset, end - offset);

    if (!component.empty() && component != ".") {
      if (component == "..") {
        error = "Guest path traversal is not permitted";
        return false;
      }
      if (component.size() > kMaximumComponentLength) {
        error = "Guest path component exceeds the configured length limit";
        return false;
      }
      if (!first) normalized.push_back('/');
      normalized.append(component);
      first = false;
    }

    if (separator == std::string_view::npos) break;
    offset = separator + 1;
  }

  if (first) {
    error = "Guest root does not identify a mounted partition";
    return false;
  }
  error.clear();
  return true;
}

}  // namespace

std::optional<GsiGuestMountNamespace> GsiGuestMountNamespace::create(
    const std::vector<GsiGuestMountedPartition>& mounted_partitions,
    std::string& error) {
  GsiGuestMountNamespace result;
  if (mounted_partitions.empty()) {
    error = "No guest partitions are mounted";
    return std::nullopt;
  }
  if (mounted_partitions.size() > kAllowedPartitions.size()) {
    error = "Mounted partition count exceeds the supported limit";
    return std::nullopt;
  }

  result.mounted_partitions_.reserve(mounted_partitions.size());
  for (const auto& partition : mounted_partitions) {
    if (!is_allowed_partition(partition.partition_name)) {
      error = "Unsupported guest partition name: " + partition.partition_name;
      return std::nullopt;
    }
    if (!is_safe_mount_point(partition.mount_point)) {
      error = "Invalid backend mount point for partition: " +
              partition.partition_name;
      return std::nullopt;
    }
    if (result.contains_partition(partition.partition_name)) {
      error = "Duplicate mounted guest partition: " + partition.partition_name;
      return std::nullopt;
    }
    result.mounted_partitions_.push_back(partition);
  }

  std::sort(result.mounted_partitions_.begin(),
            result.mounted_partitions_.end(),
            [](const auto& left, const auto& right) {
              return left.partition_name < right.partition_name;
            });
  error.clear();
  return result;
}

std::optional<GsiGuestResolvedPath> GsiGuestMountNamespace::resolve(
    std::string_view guest_absolute_path, std::string& error) const {
  std::string normalized;
  if (!normalize_guest_path(guest_absolute_path, normalized, error)) {
    return std::nullopt;
  }

  const auto separator = normalized.find('/', 1);
  const auto partition_name = normalized.substr(
      1, separator == std::string::npos ? normalized.size() - 1 : separator - 1);

  const auto found = std::find_if(
      mounted_partitions_.begin(), mounted_partitions_.end(),
      [partition_name](const auto& partition) {
        return partition.partition_name == partition_name;
      });
  if (found == mounted_partitions_.end()) {
    error = "Guest path refers to an unmounted or unsupported partition";
    return std::nullopt;
  }

  std::string relative_path;
  if (separator != std::string::npos) {
    relative_path = normalized.substr(separator + 1);
  }

  error.clear();
  return GsiGuestResolvedPath{
      found->partition_name, found->mount_point, std::move(relative_path)};
}

bool GsiGuestMountNamespace::contains_partition(
    std::string_view partition_name) const noexcept {
  return std::any_of(
      mounted_partitions_.begin(), mounted_partitions_.end(),
      [partition_name](const auto& partition) {
        return partition.partition_name == partition_name;
      });
}

std::size_t GsiGuestMountNamespace::partition_count() const noexcept {
  return mounted_partitions_.size();
}

}  // namespace zerodroid::gsi
