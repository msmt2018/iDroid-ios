// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_set_manifest.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace zerodroid::gsi {
namespace {

bool valid_name(std::string_view name) noexcept {
  return name == "system" || name == "vendor" || name == "system_ext" ||
         name == "product" || name == "odm";
}

bool valid_digest(std::string_view digest) noexcept {
  return digest.size() == 64 &&
         std::all_of(digest.begin(), digest.end(), [](unsigned char value) {
           return (value >= '0' && value <= '9') ||
                  (value >= 'a' && value <= 'f');
         });
}

std::string_view format_name(FilesystemFormat format) noexcept {
  switch (format) {
    case FilesystemFormat::kExt4: return "ext4";
    case FilesystemFormat::kErofs: return "erofs";
    case FilesystemFormat::kUnknown: return {};
  }
  return {};
}

bool parse_format(std::string_view value, FilesystemFormat& format) noexcept {
  if (value == "ext4") {
    format = FilesystemFormat::kExt4;
    return true;
  }
  if (value == "erofs") {
    format = FilesystemFormat::kErofs;
    return true;
  }
  return false;
}

bool parse_size(std::string_view value, std::uint64_t& size) noexcept {
  if (value.empty() || (value.size() > 1 && value.front() == '0')) return false;
  const auto result = std::from_chars(value.data(), value.data() + value.size(), size);
  return result.ec == std::errc{} && result.ptr == value.data() + value.size() &&
         size != 0;
}

}  // namespace

bool GsiPartitionSetManifest::encode(
    const std::vector<GsiPartitionManifestEntry>& entries,
    std::string& output, std::string& error,
    GsiPartitionManifestLimits limits) {
  if (entries.empty() || entries.size() > limits.maximum_entries) {
    error = "Manifest entry count is outside the configured limit";
    return false;
  }
  std::vector<GsiPartitionManifestEntry> sorted = entries;
  std::sort(sorted.begin(), sorted.end(),
            [](const auto& left, const auto& right) {
              return left.partition_name < right.partition_name;
            });
  if (std::none_of(sorted.begin(), sorted.end(), [](const auto& entry) {
        return entry.partition_name == "system";
      })) {
    error = "Manifest must contain the system partition";
    return false;
  }

  std::string encoded = "ZERODROID-GSI-PARTITIONS\t1\n";
  std::string previous;
  for (const auto& entry : sorted) {
    const auto format = format_name(entry.filesystem_format);
    if (!valid_name(entry.partition_name) ||
        (!previous.empty() && previous == entry.partition_name) ||
        entry.image_size_bytes == 0 || format.empty() ||
        !valid_digest(entry.sha256)) {
      error = "Manifest entry contains an invalid name, size, format or digest";
      return false;
    }
    previous = entry.partition_name;
    encoded += entry.partition_name + "\t" +
               std::to_string(entry.image_size_bytes) + "\t" +
               std::string(format) + "\t" + entry.sha256 + "\n";
    if (encoded.size() > limits.maximum_encoded_bytes) {
      error = "Encoded manifest exceeds its configured size limit";
      return false;
    }
  }
  output = std::move(encoded);
  error.clear();
  return true;
}

bool GsiPartitionSetManifest::decode(
    std::string_view input, std::vector<GsiPartitionManifestEntry>& entries,
    std::string& error, GsiPartitionManifestLimits limits) {
  if (input.empty() || input.size() > limits.maximum_encoded_bytes) {
    error = "Manifest is empty or exceeds its configured size limit";
    return false;
  }
  constexpr std::string_view kHeader = "ZERODROID-GSI-PARTITIONS\t1\n";
  if (!input.starts_with(kHeader) || input.back() != '\n') {
    error = "Manifest header or final newline is invalid";
    return false;
  }

  std::vector<GsiPartitionManifestEntry> parsed;
  std::string previous;
  std::size_t offset = kHeader.size();
  while (offset < input.size()) {
    const auto end = input.find('\n', offset);
    if (end == std::string_view::npos || end == offset) {
      error = "Manifest contains an empty or unterminated entry";
      return false;
    }
    const auto line = input.substr(offset, end - offset);
    const auto first = line.find('\t');
    const auto second = first == std::string_view::npos
                            ? first : line.find('\t', first + 1);
    const auto third = second == std::string_view::npos
                           ? second : line.find('\t', second + 1);
    if (first == std::string_view::npos ||
        second == std::string_view::npos ||
        third == std::string_view::npos ||
        line.find('\t', third + 1) != std::string_view::npos) {
      error = "Manifest entry must contain exactly four fields";
      return false;
    }

    GsiPartitionManifestEntry entry;
    entry.partition_name = std::string(line.substr(0, first));
    if (!valid_name(entry.partition_name) ||
        (!previous.empty() && entry.partition_name <= previous) ||
        !parse_size(line.substr(first + 1, second - first - 1),
                    entry.image_size_bytes) ||
        !parse_format(line.substr(second + 1, third - second - 1),
                      entry.filesystem_format) ||
        !valid_digest(line.substr(third + 1))) {
      error = "Manifest entry is invalid, duplicated or not canonically ordered";
      return false;
    }
    entry.sha256 = std::string(line.substr(third + 1));
    previous = entry.partition_name;
    parsed.push_back(std::move(entry));
    if (parsed.size() > limits.maximum_entries) {
      error = "Manifest contains too many partition entries";
      return false;
    }
    offset = end + 1;
  }

  if (parsed.empty() ||
      std::none_of(parsed.begin(), parsed.end(), [](const auto& entry) {
        return entry.partition_name == "system";
      })) {
    error = "Manifest does not describe a system partition";
    return false;
  }
  entries = std::move(parsed);
  error.clear();
  return true;
}

}  // namespace zerodroid::gsi
