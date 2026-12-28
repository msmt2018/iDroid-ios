// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_vfs.h"

#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <memory>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
using namespace zerodroid::gsi;

class TemporaryDirectory final {
 public:
  TemporaryDirectory() {
    char pattern[] = "/tmp/zerodroid-gsi-vfs-XXXXXX";
    char* created = ::mkdtemp(pattern);
    assert(created != nullptr);
    path_ = created;
    fd_ = ::open(path_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(fd_ >= 0);
  }

  ~TemporaryDirectory() {
    if (fd_ >= 0) static_cast<void>(::close(fd_));
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  [[nodiscard]] int fd() const noexcept { return fd_; }
  [[nodiscard]] const std::string& path() const noexcept { return path_; }

 private:
  std::string path_;
  int fd_ = -1;
};

void write_file(const std::string& path, std::string_view value) {
  const int fd = ::open(path.c_str(),
                        O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  assert(fd >= 0);
  std::size_t offset = 0;
  while (offset < value.size()) {
    const ssize_t count =
        ::write(fd, value.data() + offset, value.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    assert(count > 0);
    offset += static_cast<std::size_t>(count);
  }
  assert(::close(fd) == 0);
}

std::unique_ptr<GsiGuestFileAccess> make_access(
    TemporaryDirectory& system, TemporaryDirectory& vendor) {
  std::string error;
  const std::vector<GsiGuestMountedPartition> mounted = {
      {"system", "/guest/system"}, {"vendor", "/guest/vendor"}};
  auto guest_namespace = GsiGuestMountNamespace::create(mounted, error);
  assert(guest_namespace.has_value());
  const std::vector<GsiGuestPartitionRoot> roots = {
      {"system", system.fd()}, {"vendor", vendor.fd()}};
  auto access = GsiGuestFileAccess::create(std::move(*guest_namespace), roots,
                                           error);
  assert(access != nullptr);
  assert(error.empty());
  return access;
}

void test_mount_instances_are_isolated() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/build.prop", "ro.build.version.sdk=35");

  GsiGuestVfs first(make_access(system, vendor));
  GsiGuestVfs second(make_access(system, vendor));
  assert(first.mount_instance() != 0);
  assert(second.mount_instance() != 0);
  assert(first.mount_instance() != second.mount_instance());

  GsiGuestVfs explicitly_scoped(make_access(system, vendor), 9001);
  assert(explicitly_scoped.mount_instance() == 9001);

  std::string error;
  GsiGuestNodeMetadata metadata;
  assert(first.stat_path("/system/build.prop", metadata, error));
  assert(first.metadata_cache_sizes().dentries == 1);
  assert(second.metadata_cache_sizes().dentries == 0);
  assert(explicitly_scoped.metadata_cache_sizes().dentries == 0);
}

void test_stat_caches_metadata_and_clear_releases_entries() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/etc").c_str(), 0700) == 0);
  write_file(system.path() + "/etc/build.prop", "sdk=35");

  GsiGuestVfs vfs(make_access(system, vendor), 77, 8, 8);
  std::string error;
  GsiGuestNodeMetadata first;
  assert(vfs.stat_path("/system/etc/build.prop", first, error));
  assert(error.empty());
  assert(first.type == GsiGuestDirectoryEntryType::kRegularFile);
  assert(first.size == 6);
  const auto populated = vfs.metadata_cache_sizes();
  assert(populated.dentries == 1);
  assert(populated.inodes == 1);

  write_file(system.path() + "/etc/build.prop", "sdk=35;updated=true");
  GsiGuestNodeMetadata refreshed;
  assert(vfs.stat_path("/system/etc/build.prop", refreshed, error));
  assert(refreshed.device == first.device);
  assert(refreshed.inode == first.inode);
  assert(refreshed.size == 19);

  vfs.clear_metadata_caches();
  const auto cleared = vfs.metadata_cache_sizes();
  assert(cleared.dentries == 0);
  assert(cleared.inodes == 0);

  GsiGuestNodeMetadata after_clear;
  assert(vfs.stat_path("/system/etc/build.prop", after_clear, error));
  assert(after_clear.size == 19);
  assert(vfs.metadata_cache_sizes().dentries == 1);
  assert(vfs.metadata_cache_sizes().inodes == 1);
}

void test_symlink_is_reported_but_never_followed() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  TemporaryDirectory outside;
  write_file(outside.path() + "/secret", "host-secret");
  assert(::symlink(outside.path().c_str(),
                   (system.path() + "/escape").c_str()) == 0);

  GsiGuestVfs vfs(make_access(system, vendor));
  std::string error;
  GsiGuestNodeMetadata metadata;
  assert(vfs.stat_path("/system/escape", metadata, error));
  assert(metadata.type == GsiGuestDirectoryEntryType::kSymbolicLink);
  assert((metadata.mode & S_IFMT) == S_IFLNK);

  assert(!vfs.stat_path("/system/escape/secret", metadata, error));
  assert(!error.empty());
  assert(vfs.list_directory("/system/escape", error).empty());
  assert(!error.empty());
  assert(vfs.open_file_read_only("/system/escape/secret", error) == nullptr);
  assert(!error.empty());
}

void test_directory_listing_is_sorted_and_bounded_by_actual_entries() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/bin").c_str(), 0700) == 0);
  write_file(system.path() + "/bin/zeta", "z");
  write_file(system.path() + "/bin/alpha", "a");
  assert(::mkdir((system.path() + "/bin/middle").c_str(), 0700) == 0);

  GsiGuestVfs vfs(make_access(system, vendor));
  std::string error;
  const auto entries = vfs.list_directory("/system/bin", error);
  assert(error.empty());
  assert(entries.size() == 3);
  assert(entries[0].name == "alpha");
  assert(entries[1].name == "middle");
  assert(entries[1].type == GsiGuestDirectoryEntryType::kDirectory);
  assert(entries[2].name == "zeta");
  assert(entries[2].type == GsiGuestDirectoryEntryType::kRegularFile);
  assert(entries[0].size == 1);
  const auto cached = vfs.metadata_cache_sizes();
  assert(cached.dentries == 3);
  assert(cached.inodes == 3);
  assert(vfs.invalidate_directory_entries("/system/bin", error) == 3);
  assert(error.empty());
  assert(vfs.metadata_cache_sizes().dentries == 0);
  assert(vfs.metadata_cache_sizes().inodes == 3);
}

void test_dentry_invalidation_is_scoped_to_parent_identity() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/first").c_str(), 0700) == 0);
  assert(::mkdir((system.path() + "/second").c_str(), 0700) == 0);
  write_file(system.path() + "/first/build.prop", "first");
  write_file(system.path() + "/second/build.prop", "second");

  GsiGuestVfs vfs(make_access(system, vendor), 811);
  std::string error;
  GsiGuestNodeMetadata first;
  GsiGuestNodeMetadata second;
  assert(vfs.stat_path("/system/first/build.prop", first, error));
  assert(vfs.stat_path("/system/second/build.prop", second, error));
  assert(vfs.metadata_cache_sizes().dentries == 2);

  const std::size_t removed =
      vfs.invalidate_directory_entries("/system/first", error);
  assert(error.empty());
  assert(removed == 1);
  assert(vfs.metadata_cache_sizes().dentries == 1);

  GsiGuestNodeMetadata second_again;
  assert(vfs.stat_path("/system/second/build.prop", second_again, error));
  assert(second_again.inode == second.inode);
  assert(vfs.metadata_cache_sizes().dentries == 1);

  assert(vfs.invalidate_directory_entries("/system/first/build.prop", error) == 0);
  assert(!error.empty());
  assert(vfs.metadata_cache_sizes().dentries == 1);
}

void test_partition_root_stat_has_no_dentry_entry() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  GsiGuestVfs vfs(make_access(system, vendor));

  std::string error;
  GsiGuestNodeMetadata metadata;
  assert(vfs.stat_path("/system", metadata, error));
  assert(error.empty());
  assert(metadata.type == GsiGuestDirectoryEntryType::kDirectory);
  const auto sizes = vfs.metadata_cache_sizes();
  assert(sizes.dentries == 0);
  assert(sizes.inodes == 1);
}

}  // namespace

int main() {
  test_mount_instances_are_isolated();
  test_stat_caches_metadata_and_clear_releases_entries();
  test_symlink_is_reported_but_never_followed();
  test_directory_listing_is_sorted_and_bounded_by_actual_entries();
  test_partition_root_stat_has_no_dentry_entry();
  test_dentry_invalidation_is_scoped_to_parent_identity();
  return 0;
}
