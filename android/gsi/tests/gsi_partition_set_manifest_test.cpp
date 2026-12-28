// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_set_manifest.h"

#include <cassert>
#include <string>
#include <vector>

namespace {
using namespace zerodroid::gsi;

std::vector<GsiPartitionManifestEntry> sample() {
  return {
      {"vendor", 4096, FilesystemFormat::kExt4, std::string(64, 'b')},
      {"system", 8192, FilesystemFormat::kErofs, std::string(64, 'a')},
  };
}

void test_round_trip_and_canonical_order() {
  std::string encoded;
  std::string error;
  assert(GsiPartitionSetManifest::encode(sample(), encoded, error));
  assert(encoded.starts_with("ZERODROID-GSI-PARTITIONS\t1\n"));
  assert(encoded.find("system\t8192\terofs\t") <
         encoded.find("vendor\t4096\text4\t"));
  std::vector<GsiPartitionManifestEntry> decoded;
  assert(GsiPartitionSetManifest::decode(encoded, decoded, error));
  assert(decoded.size() == 2);
  assert(decoded[0].partition_name == "system");
  assert(decoded[0].filesystem_format == FilesystemFormat::kErofs);
  assert(decoded[1].sha256 == std::string(64, 'b'));
}

void test_rejects_missing_system_and_invalid_digest() {
  std::string encoded;
  std::string error;
  const std::vector<GsiPartitionManifestEntry> no_system = {
      {"vendor", 4096, FilesystemFormat::kExt4, std::string(64, 'b')}};
  assert(!GsiPartitionSetManifest::encode(no_system, encoded, error));
  auto invalid = sample();
  invalid[0].sha256[0] = 'G';
  assert(!GsiPartitionSetManifest::encode(invalid, encoded, error));
}

void test_rejects_duplicate_and_noncanonical_entries() {
  std::string error;
  std::vector<GsiPartitionManifestEntry> decoded;
  const std::string duplicate =
      "ZERODROID-GSI-PARTITIONS\t1\n"
      "system\t8\text4\t" + std::string(64, 'a') + "\n"
      "system\t8\text4\t" + std::string(64, 'b') + "\n";
  assert(!GsiPartitionSetManifest::decode(duplicate, decoded, error));
  const std::string unsorted =
      "ZERODROID-GSI-PARTITIONS\t1\n"
      "vendor\t8\text4\t" + std::string(64, 'b') + "\n"
      "system\t8\text4\t" + std::string(64, 'a') + "\n";
  assert(!GsiPartitionSetManifest::decode(unsorted, decoded, error));
}

void test_rejects_unknown_version_and_extra_fields() {
  std::string error;
  std::vector<GsiPartitionManifestEntry> decoded;
  const std::string unknown =
      "ZERODROID-GSI-PARTITIONS\t2\nsystem\t8\text4\t" +
      std::string(64, 'a') + "\n";
  assert(!GsiPartitionSetManifest::decode(unknown, decoded, error));
  const std::string extra =
      "ZERODROID-GSI-PARTITIONS\t1\nsystem\t8\text4\t" +
      std::string(64, 'a') + "\textra\n";
  assert(!GsiPartitionSetManifest::decode(extra, decoded, error));
}

}  // namespace

int main() {
  test_round_trip_and_canonical_order();
  test_rejects_missing_system_and_invalid_digest();
  test_rejects_duplicate_and_noncanonical_entries();
  test_rejects_unknown_version_and_extra_fields();
  return 0;
}
