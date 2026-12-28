// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_file_access.h"
#include "zerodroid/gsi/gsi_guest_vfs.h"

#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
using namespace zerodroid::gsi;

class TemporaryDirectory final {
 public:
  TemporaryDirectory() {
    char pattern[] = "/tmp/zerodroid-gsi-file-access-XXXXXX";
    char* created = ::mkdtemp(pattern);
    assert(created != nullptr);
    path_ = created;
    fd_ = ::open(path_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(fd_ >= 0);
  }
  ~TemporaryDirectory() {
    if (fd_ >= 0) ::close(fd_);
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  int fd() const noexcept { return fd_; }
  const std::string& path() const noexcept { return path_; }
 private:
  std::string path_;
  int fd_ = -1;
};

void write_file(const std::string& path, std::string_view value) {
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                        0600);
  assert(fd >= 0);
  const auto written = ::write(fd, value.data(), value.size());
  assert(written == static_cast<ssize_t>(value.size()));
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

void test_reads_regular_file_relative_to_partition_root() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/bin").c_str(), 0700) == 0);
  write_file(system.path() + "/bin/linker64", "guest-linker");
  auto access = make_access(system, vendor);

  std::string error;
  auto file = access->open_read_only("/system/bin/linker64", error);
  assert(file != nullptr);
  assert(file->size() == 12);
  char content[12]{};
  assert(file->read_at(0, content, sizeof(content), error));
  assert(std::string_view(content, sizeof(content)) == "guest-linker");
  assert(error.empty());
}

void test_rejects_symlink_escape_and_symlink_inside_root() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  TemporaryDirectory outside;
  write_file(outside.path() + "/secret", "host-secret");
  assert(::symlink(outside.path().c_str(),
                   (system.path() + "/escape").c_str()) == 0);
  assert(::symlink("missing-target",
                   (system.path() + "/dangling").c_str()) == 0);
  auto access = make_access(system, vendor);

  std::string error;
  assert(!access->open_read_only("/system/escape/secret", error));
  assert(!error.empty());
  assert(!access->open_read_only("/system/dangling", error));
  assert(!error.empty());
}

void test_rejects_directories_and_invalid_paths() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/directory").c_str(), 0700) == 0);
  auto access = make_access(system, vendor);

  std::string error;
  assert(!access->open_read_only("/system/directory", error));
  assert(!access->open_read_only("/system", error));
  assert(!access->open_read_only("/system/../vendor/file", error));
  assert(!access->open_read_only("/odm/etc/config", error));
}

void test_lists_directory_entries_without_following_symlinks() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  TemporaryDirectory outside;
  assert(::mkdir((system.path() + "/bin").c_str(), 0700) == 0);
  write_file(system.path() + "/bin/linker64", "guest-linker");
  write_file(outside.path() + "/secret", "host-secret");
  assert(::symlink(outside.path().c_str(),
                   (system.path() + "/escape").c_str()) == 0);

  auto access = make_access(system, vendor);
  GsiGuestVfs vfs(std::move(access));
  std::string error;
  const auto root_entries = vfs.list_directory("/system", error);
  assert(error.empty());
  assert(root_entries.size() == 2);
  assert(root_entries[0].name == "bin");
  assert(root_entries[0].type == GsiGuestDirectoryEntryType::kDirectory);
  assert(root_entries[1].name == "escape");
  assert(root_entries[1].type == GsiGuestDirectoryEntryType::kSymbolicLink);

  const auto bin_entries = vfs.list_directory("/system/bin", error);
  assert(error.empty());
  assert(bin_entries.size() == 1);
  assert(bin_entries[0].name == "linker64");
  assert(bin_entries[0].type == GsiGuestDirectoryEntryType::kRegularFile);
  assert(bin_entries[0].size == 12);
  assert(vfs.list_directory("/system/escape", error).empty());
  assert(!error.empty());
}

void test_stat_reports_metadata_without_following_symlinks() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  TemporaryDirectory outside;
  assert(::mkdir((system.path() + "/bin").c_str(), 0750) == 0);
  write_file(system.path() + "/bin/linker64", "guest-linker");
  write_file(outside.path() + "/secret", "host-secret");
  assert(::symlink(outside.path().c_str(),
                   (system.path() + "/escape").c_str()) == 0);

  GsiGuestVfs vfs(make_access(system, vendor));
  std::string error;
  GsiGuestNodeMetadata metadata;
  assert(vfs.stat_path("/system/bin/linker64", metadata, error));
  assert(error.empty());
  assert(metadata.type == GsiGuestDirectoryEntryType::kRegularFile);
  assert(metadata.size == 12);
  assert(metadata.inode != 0);
  const auto sizes = vfs.metadata_cache_sizes();
  assert(sizes.dentries >= 1 && sizes.inodes >= 1);
  assert(vfs.mount_instance() != 0);
  GsiGuestNodeMetadata second;
  assert(vfs.stat_path("/system/bin/linker64", second, error));
  assert(second.device == metadata.device && second.inode == metadata.inode);
  assert(vfs.metadata_cache_sizes().dentries == sizes.dentries);
  vfs.clear_metadata_caches();
  assert(vfs.metadata_cache_sizes().dentries == 0);
  assert(vfs.metadata_cache_sizes().inodes == 0);
  assert(vfs.stat_path("/system/bin/linker64", second, error));
  assert(metadata.device != 0);
  assert(metadata.link_count >= 1);
  assert((metadata.mode & S_IFMT) == S_IFREG);

  assert(vfs.stat_path("/system/bin", metadata, error));
  assert(metadata.type == GsiGuestDirectoryEntryType::kDirectory);
  assert((metadata.mode & S_IFMT) == S_IFDIR);

  assert(vfs.stat_path("/system/escape", metadata, error));
  assert(metadata.type == GsiGuestDirectoryEntryType::kSymbolicLink);
  assert((metadata.mode & S_IFMT) == S_IFLNK);
  assert(!vfs.stat_path("/system/escape/secret", metadata, error));
  assert(!error.empty());
}

void test_handles_are_independent_of_access_object_lifetime() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/build.prop", "ro.build.version.sdk=35");
  std::string error;
  std::unique_ptr<GsiGuestFileHandle> file;
  {
    const std::vector<GsiGuestMountedPartition> mounted = {
        {"system", "/guest/system"}, {"vendor", "/guest/vendor"}};
    auto guest_namespace = GsiGuestMountNamespace::create(mounted, error);
    assert(guest_namespace.has_value());
    const std::vector<GsiGuestPartitionRoot> roots = {
        {"system", system.fd()}, {"vendor", vendor.fd()}};
    auto access = GsiGuestFileAccess::create(std::move(*guest_namespace),
                                             roots, error);
    assert(access != nullptr);
    file = access->open_read_only("/system/build.prop", error);
    assert(file != nullptr);
  }
  char content[23]{};
  assert(file->read_at(0, content, sizeof(content), error));
  assert(std::string_view(content, sizeof(content)) == "ro.build.version.sdk=35");
}

}  // namespace

int main() {
  test_reads_regular_file_relative_to_partition_root();
  test_rejects_symlink_escape_and_symlink_inside_root();
  test_rejects_directories_and_invalid_paths();
  test_lists_directory_entries_without_following_symlinks();
  test_stat_reports_metadata_without_following_symlinks();
  test_handles_are_independent_of_access_object_lifetime();
  return 0;
}
