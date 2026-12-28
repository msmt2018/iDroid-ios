// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_import_storage.h"
#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <unistd.h>

namespace {
using namespace zerodroid::gsi;

class TemporaryDirectory final {
 public:
  TemporaryDirectory() {
    std::array<char, 64> pattern{};
    const std::string prefix = "/tmp/zerodroid-gsi-store-XXXXXX";
    std::copy(prefix.begin(), prefix.end(), pattern.begin());
    char* created = ::mkdtemp(pattern.data());
    assert(created != nullptr);
    path_ = created;
  }
  ~TemporaryDirectory() { std::filesystem::remove_all(path_); }
  const std::string& path() const noexcept { return path_; }
 private:
  std::string path_;
};

std::vector<std::uint8_t> bytes(std::uint8_t seed, std::size_t size) {
  std::vector<std::uint8_t> result(size);
  for (std::size_t index = 0; index < size; ++index)
    result[index] = static_cast<std::uint8_t>(seed + index * 17U);
  return result;
}

std::string sha256(const std::vector<std::uint8_t>& content) {
  Sha256 digest;
  digest.update(content);
  return digest.finish();
}

std::vector<GsiPartitionSetTransactionDescriptor> descriptors(
    const std::vector<std::uint8_t>& system,
    const std::vector<std::uint8_t>& vendor) {
  return {{"system", system.size(), FilesystemFormat::kExt4, sha256(system)},
          {"vendor", vendor.size(), FilesystemFormat::kExt4, sha256(vendor)}};
}

void write_partition(GsiPartitionSetWriteTransaction& transaction,
                     std::string_view name,
                     const std::vector<std::uint8_t>& content) {
  std::string error;
  assert(transaction.write_partition(name, content, error));
}

std::vector<std::uint8_t> read_source(const GuestImageSource& source) {
  std::vector<std::uint8_t> result(static_cast<std::size_t>(source.size()));
  std::string error;
  assert(source.read_at(0, result.data(), result.size(), error));
  return result;
}

void test_atomic_generation_commit_and_readback() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  const auto system = bytes(3, 8192);
  const auto vendor = bytes(7, 4096);
  std::string error;
  auto transaction = storage.begin_partition_set(
      descriptors(system, vendor), error);
  assert(transaction != nullptr);
  write_partition(*transaction, "system", system);
  write_partition(*transaction, "vendor", vendor);
  assert(transaction->commit_set(error));
  auto system_source = storage.open_current_partition("system", error);
  auto vendor_source = storage.open_current_partition("vendor", error);
  assert(system_source != nullptr && vendor_source != nullptr);
  assert(read_source(*system_source) == system);
  assert(read_source(*vendor_source) == vendor);
}

void test_snapshot_pins_one_generation_across_replacement() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  const auto system = bytes(3, 8192);
  const auto vendor = bytes(7, 4096);
  std::string error;
  auto first = storage.begin_partition_set(descriptors(system, vendor), error);
  assert(first != nullptr);
  write_partition(*first, "system", system);
  write_partition(*first, "vendor", vendor);
  assert(first->commit_set(error));

  auto pinned = storage.open_current_set(error);
  assert(pinned != nullptr);
  assert(pinned->partition_names().size() == 2);
  assert(pinned->partition_descriptors().size() == 2);
  assert(pinned->partition_descriptors()[0].partition_name == "system");
  assert(pinned->partition_descriptors()[0].sha256 == sha256(system));
  const std::string pinned_generation(pinned->generation_id());

  const auto replacement_system = bytes(19, 8192);
  auto second = storage.begin_partition_set(
      descriptors(replacement_system, vendor), error);
  assert(second != nullptr);
  write_partition(*second, "system", replacement_system);
  write_partition(*second, "vendor", vendor);
  assert(second->commit_set(error));

  auto old_system = pinned->open_partition("system", error);
  auto old_vendor = pinned->open_partition("vendor", error);
  auto current = storage.open_current_set(error);
  assert(old_system != nullptr && old_vendor != nullptr && current != nullptr);
  assert(current->generation_id() != pinned_generation);
  assert(read_source(*old_system) == system);
  assert(read_source(*old_vendor) == vendor);

  auto new_system = current->open_partition("system", error);
  assert(new_system != nullptr);
  assert(read_source(*new_system) == replacement_system);
  assert(pinned->open_partition("product", error) == nullptr);
}

void test_incomplete_set_never_replaces_current_generation() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  const auto system = bytes(3, 8192);
  const auto vendor = bytes(7, 4096);
  std::string error;
  auto first = storage.begin_partition_set(descriptors(system, vendor), error);
  assert(first != nullptr);
  write_partition(*first, "system", system);
  write_partition(*first, "vendor", vendor);
  assert(first->commit_set(error));

  const auto replacement_system = bytes(9, 8192);
  auto second = storage.begin_partition_set(
      descriptors(replacement_system, vendor), error);
  assert(second != nullptr);
  write_partition(*second, "system", replacement_system);
  assert(!second->commit_set(error));
  second->rollback_set();

  auto current = storage.open_current_partition("system", error);
  assert(current != nullptr);
  assert(read_source(*current) == system);
}

void test_rejects_unsafe_partition_names_and_duplicate_descriptors() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  std::string error;
  const std::vector<GsiPartitionSetTransactionDescriptor> traversal = {
      {"../system", 4096, FilesystemFormat::kExt4, std::string(64, 'a')}};
  assert(storage.begin_partition_set(traversal, error) == nullptr);
  const std::vector<GsiPartitionSetTransactionDescriptor> duplicates = {
      {"system", 4096, FilesystemFormat::kExt4, std::string(64, 'a')},
      {"system", 4096, FilesystemFormat::kExt4, std::string(64, 'b')}};
  assert(storage.begin_partition_set(duplicates, error) == nullptr);
}

void test_cancelled_transaction_is_not_visible() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  const auto system = bytes(1, 4096);
  const auto vendor = bytes(2, 4096);
  std::string error;
  auto transaction = storage.begin_partition_set(
      descriptors(system, vendor), error);
  assert(transaction != nullptr);
  write_partition(*transaction, "system", system);
  transaction->rollback_set();
  assert(storage.open_current_partition("system", error) == nullptr);
}

void test_rejects_malformed_current_pointer() {
  TemporaryDirectory directory;
  {
    std::ofstream pointer(directory.path() + "/CURRENT");
    pointer << "../outside\n";
  }
  PosixGsiPartitionSetStorage storage(directory.path());
  std::string error;
  assert(storage.open_current_partition("system", error) == nullptr);
  assert(error == "Current generation pointer is malformed");
}

void test_rejects_non_regular_current_pointer_without_blocking() {
  TemporaryDirectory directory;
  assert(::mkfifo((directory.path() + "/CURRENT").c_str(), 0600) == 0);
  PosixGsiPartitionSetStorage storage(directory.path());
  std::string error;
  assert(storage.open_current_partition("system", error) == nullptr);
  assert(error == "Current generation pointer is not a bounded regular file");
}

void test_rejects_committed_partition_tampering() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  const auto system = bytes(31, 4096);
  const auto vendor = bytes(41, 2048);
  std::string error;
  auto transaction = storage.begin_partition_set(descriptors(system, vendor), error);
  assert(transaction != nullptr);
  write_partition(*transaction, "system", system);
  write_partition(*transaction, "vendor", vendor);
  assert(transaction->commit_set(error));
  auto current = storage.open_current_set(error);
  assert(current != nullptr);
  const std::string generation(current->generation_id());
  current.reset();
  const std::string path = directory.path() + "/sets/" + generation + "/vendor";
  {
    std::fstream image(path, std::ios::in | std::ios::out | std::ios::binary);
    assert(image.good());
    image.seekp(0);
    const char changed = 'X';
    image.write(&changed, 1);
    image.flush();
    assert(image.good());
  }
  assert(storage.open_current_set(error) == nullptr);
  assert(error == "vendor: committed SHA-256 disagrees with manifest");
}

void test_rejects_missing_manifest() {
  TemporaryDirectory directory;
  PosixGsiPartitionSetStorage storage(directory.path());
  const auto system = bytes(4, 4096);
  const auto vendor = bytes(5, 2048);
  std::string error;
  auto transaction = storage.begin_partition_set(descriptors(system, vendor), error);
  assert(transaction != nullptr);
  write_partition(*transaction, "system", system);
  write_partition(*transaction, "vendor", vendor);
  assert(transaction->commit_set(error));
  auto current = storage.open_current_set(error);
  assert(current != nullptr);
  const std::string generation(current->generation_id());
  current.reset();
  assert(::unlink((directory.path() + "/sets/" + generation + "/MANIFEST").c_str()) == 0);
  assert(storage.open_current_set(error) == nullptr);
}

}  // namespace

int main() {
  test_atomic_generation_commit_and_readback();
  test_snapshot_pins_one_generation_across_replacement();
  test_incomplete_set_never_replaces_current_generation();
  test_rejects_unsafe_partition_names_and_duplicate_descriptors();
  test_cancelled_transaction_is_not_visible();
  test_rejects_malformed_current_pointer();
  test_rejects_non_regular_current_pointer_without_blocking();
  test_rejects_committed_partition_tampering();
  test_rejects_missing_manifest();
  return 0;
}
