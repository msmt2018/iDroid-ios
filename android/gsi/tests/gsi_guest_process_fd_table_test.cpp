// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_process_fd_table.h"

#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
using namespace zerodroid::gsi;

class TemporaryDirectory final {
 public:
  TemporaryDirectory() {
    char pattern[] = "/tmp/zerodroid-gsi-process-fd-XXXXXX";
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

std::shared_ptr<GsiGuestVfs> make_vfs(TemporaryDirectory& system,
                                      TemporaryDirectory& vendor) {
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
  return std::make_shared<GsiGuestVfs>(std::move(access));
}

void test_open_read_seek_and_eof() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/payload", "abcdef");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;

  const int fd = table.open_read_only("/system/payload", GsiGuestFdFlag::kNone,
                                      error);
  assert(fd == 3);
  char buffer[8]{};
  assert(table.read(fd, buffer, 3, error) == 3);
  assert(std::string_view(buffer, 3) == "abc");
  std::uint64_t offset = 0;
  assert(table.seek(fd, -1, 2, offset, error));
  assert(offset == 5);
  assert(table.read(fd, buffer, sizeof(buffer), error) == 1);
  assert(buffer[0] == 'f');
  assert(table.read(fd, buffer, sizeof(buffer), error) == 0);
  assert(error.empty());
}

void test_dup_shares_open_file_description_offset() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/payload", "abcdef");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;

  const int first = table.open_read_only("/system/payload",
                                         GsiGuestFdFlag::kNone, error);
  const int second = table.duplicate(first, GsiGuestFdFlag::kNone, error);
  assert(first == 3);
  assert(second == 4);
  char buffer[2]{};
  assert(table.read(first, buffer, 2, error) == 2);
  assert(std::string_view(buffer, 2) == "ab");
  assert(table.read(second, buffer, 2, error) == 2);
  assert(std::string_view(buffer, 2) == "cd");
  GsiGuestFdStat stat;
  assert(table.get_stat(first, stat, error));
  assert(stat.offset == 4);
}

void test_dup2_replaces_target_and_self_dup_is_noop() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/one", "111");
  write_file(system.path() + "/two", "222");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;

  const int first = table.open_read_only("/system/one", GsiGuestFdFlag::kNone,
                                         error);
  const int second = table.open_read_only("/system/two", GsiGuestFdFlag::kNone,
                                          error);
  assert(table.duplicate_to(first, second, error));
  GsiGuestFdStat stat;
  assert(table.get_stat(second, stat, error));
  assert(!stat.close_on_exec);
  assert(table.duplicate_to(first, first, error));
  assert(table.get_stat(first, stat, error));
  assert(!stat.close_on_exec);
  char buffer[3]{};
  assert(table.read(second, buffer, sizeof(buffer), error) == 3);
  assert(std::string_view(buffer, sizeof(buffer)) == "111");
}

void test_close_on_exec_and_descriptor_reuse() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/payload", "data");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;

  const int cloexec = table.open_read_only(
      "/system/payload", GsiGuestFdFlag::kCloseOnExec, error);
  const int persistent = table.open_read_only(
      "/system/payload", GsiGuestFdFlag::kNone, error);
  assert(cloexec == 3);
  assert(persistent == 4);
  assert(table.close_on_exec() == 1);
  assert(table.size() == 1);
  GsiGuestFdStat closed_stat;
  assert(!table.get_stat(cloexec, closed_stat, error));
  const int reused = table.open_read_only(
      "/system/payload", GsiGuestFdFlag::kNone, error);
  assert(reused == 3);
  assert(table.close(persistent, error));
  assert(!table.close(persistent, error));
}

void test_directory_open_read_and_dup_share_cursor() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/bin").c_str(), 0700) == 0);
  write_file(system.path() + "/bin/alpha", "a");
  write_file(system.path() + "/bin/beta", "b");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;
  const int directory = table.open_directory("/system/bin",
      GsiGuestFdFlag::kNone, error);
  assert(directory == 3);
  const int duplicate = table.duplicate(directory, GsiGuestFdFlag::kCloseOnExec,
                                        error);
  assert(duplicate == 4);
  std::optional<GsiGuestDirectoryEntry> entry;
  assert(table.read_directory(directory, entry, error));
  assert(entry.has_value());
  const std::string first_name = entry->name;
  assert(table.read_directory(duplicate, entry, error));
  assert(entry.has_value());
  assert(entry->name != first_name);
  assert(table.read_directory(directory, entry, error));
  assert(!entry.has_value());
  GsiGuestFdStat stat;
  assert(table.get_stat(directory, stat, error));
  assert(stat.offset == 0);
  assert(stat.size == 0);
  assert(table.close_on_exec() == 1);
  assert(table.size() == 1);
}

void test_directory_cursor_stat_and_independent_open_descriptions() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/dir").c_str(), 0700) == 0);
  write_file(system.path() + "/dir/a", "a");
  write_file(system.path() + "/dir/b", "b");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;
  const int first = table.open_directory("/system/dir", GsiGuestFdFlag::kNone,
                                         error);
  const int duplicate = table.duplicate(first, GsiGuestFdFlag::kNone, error);
  const int independent = table.open_directory("/system/dir",
      GsiGuestFdFlag::kNone, error);
  assert(first >= 0 && duplicate >= 0 && independent >= 0);
  std::optional<GsiGuestDirectoryEntry> entry;
  assert(table.read_directory(first, entry, error));
  assert(entry.has_value());
  GsiGuestFdStat stat;
  assert(table.get_stat(duplicate, stat, error));
  assert(stat.kind == GsiGuestFdKind::kDirectory);
  assert(stat.offset == 0);
  assert(stat.directory_entries_read == 1);
  assert(table.read_directory(duplicate, entry, error));
  assert(entry.has_value());
  assert(table.get_stat(first, stat, error));
  assert(stat.directory_entries_read == 2);
  assert(table.get_stat(independent, stat, error));
  assert(stat.directory_entries_read == 0);
  assert(table.read_directory(independent, entry, error));
  assert(entry.has_value());
  assert(table.get_stat(independent, stat, error));
  assert(stat.directory_entries_read == 1);
}

void test_directory_fd_rejects_file_io_and_file_fd_rejects_readdir() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/dir").c_str(), 0700) == 0);
  write_file(system.path() + "/file", "x");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;
  const int directory = table.open_directory("/system/dir",
      GsiGuestFdFlag::kNone, error);
  const int file = table.open_read_only("/system/file",
      GsiGuestFdFlag::kNone, error);
  char byte = 0;
  assert(table.read(directory, &byte, 1, error) == 0);
  assert(!error.empty());
  std::optional<GsiGuestDirectoryEntry> entry;
  assert(!table.read_directory(file, entry, error));
  assert(!error.empty());
  std::uint64_t offset = 0;
  assert(!table.seek(directory, 0, 0, offset, error));
}

void test_empty_directory_symlink_metadata_and_no_follow_open() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/empty").c_str(), 0700) == 0);
  assert(::mkdir((system.path() + "/entries").c_str(), 0700) == 0);
  write_file(system.path() + "/entries/target", "safe");
  assert(::symlink("target", (system.path() + "/entries/link").c_str()) == 0);
  assert(::symlink("entries", (system.path() + "/linked-directory").c_str()) == 0);
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;

  const int empty = table.open_directory("/system/empty",
      GsiGuestFdFlag::kNone, error);
  assert(empty >= 0);
  std::optional<GsiGuestDirectoryEntry> entry;
  assert(table.read_directory(empty, entry, error));
  assert(!entry.has_value());
  assert(error.empty());

  const int entries = table.open_directory("/system/entries",
      GsiGuestFdFlag::kNone, error);
  assert(entries >= 0);
  bool saw_link = false;
  for (;;) {
    assert(table.read_directory(entries, entry, error));
    if (!entry.has_value()) break;
    if (entry->name == "link") {
      saw_link = true;
      assert(entry->type == GsiGuestDirectoryEntryType::kSymbolicLink);
    }
  }
  assert(saw_link);

  assert(table.open_directory("/system/linked-directory",
      GsiGuestFdFlag::kNone, error) < 0);
  assert(!error.empty());
  assert(table.open_directory("/system/entries/link",
      GsiGuestFdFlag::kNone, error) < 0);
  assert(!error.empty());
}

void test_close_all_releases_directory_descriptors() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/dir").c_str(), 0700) == 0);
  write_file(system.path() + "/dir/file", "x");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;
  const int directory = table.open_directory("/system/dir",
      GsiGuestFdFlag::kNone, error);
  assert(directory >= 0);
  table.close_all();
  assert(table.size() == 0);
  std::optional<GsiGuestDirectoryEntry> entry;
  assert(!table.read_directory(directory, entry, error));
  assert(!error.empty());
}


void test_concurrent_directory_iteration_through_duplicated_descriptors() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  assert(::mkdir((system.path() + "/concurrent").c_str(), 0700) == 0);
  constexpr std::size_t kEntryCount = 128;
  for (std::size_t index = 0; index < kEntryCount; ++index) {
    write_file(system.path() + "/concurrent/entry-" + std::to_string(index),
               "x");
  }

  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;
  const int original = table.open_directory(
      "/system/concurrent", GsiGuestFdFlag::kNone, error);
  assert(original >= 0);

  constexpr std::size_t kWorkerCount = 4;
  std::vector<int> descriptors;
  descriptors.reserve(kWorkerCount);
  descriptors.push_back(original);
  for (std::size_t index = 1; index < kWorkerCount; ++index) {
    const int duplicate = table.duplicate(
        original, GsiGuestFdFlag::kNone, error);
    assert(duplicate >= 0);
    descriptors.push_back(duplicate);
  }

  std::mutex names_mutex;
  std::unordered_set<std::string> names;
  std::mutex errors_mutex;
  std::vector<std::string> errors;
  std::vector<std::thread> workers;
  workers.reserve(kWorkerCount);
  for (const int descriptor : descriptors) {
    workers.emplace_back([&, descriptor] {
      for (;;) {
        std::optional<GsiGuestDirectoryEntry> entry;
        std::string worker_error;
        if (!table.read_directory(descriptor, entry, worker_error)) {
          std::lock_guard lock(errors_mutex);
          errors.push_back(std::move(worker_error));
          return;
        }
        if (!entry.has_value()) return;
        std::lock_guard lock(names_mutex);
        const auto inserted = names.insert(entry->name);
        if (!inserted.second) {
          std::lock_guard error_lock(errors_mutex);
          errors.emplace_back("Directory entry was returned more than once");
          return;
        }
      }
    });
  }
  for (auto& worker : workers) worker.join();

  assert(errors.empty());
  assert(names.size() == kEntryCount);
  for (std::size_t index = 0; index < kEntryCount; ++index) {
    assert(names.contains("entry-" + std::to_string(index)));
  }

  GsiGuestFdStat stat;
  assert(table.get_stat(original, stat, error));
  assert(stat.kind == GsiGuestFdKind::kDirectory);
  assert(stat.directory_entries_read == kEntryCount);
}

void test_pread_does_not_change_shared_offset_and_close_all() {
  TemporaryDirectory system;
  TemporaryDirectory vendor;
  write_file(system.path() + "/payload", "abcdef");
  GsiGuestProcessFdTable table(make_vfs(system, vendor));
  std::string error;

  const int fd = table.open_read_only("/system/payload", GsiGuestFdFlag::kNone,
                                      error);
  char buffer[2]{};
  assert(table.pread(fd, buffer, 2, 2, error) == 2);
  assert(std::string_view(buffer, 2) == "cd");
  GsiGuestFdStat stat;
  assert(table.get_stat(fd, stat, error));
  assert(stat.offset == 0);
  table.close_all();
  assert(table.size() == 0);
  assert(table.read(fd, buffer, sizeof(buffer), error) == 0);
  assert(!error.empty());
}

}  // namespace

int main() {
  test_open_read_seek_and_eof();
  test_dup_shares_open_file_description_offset();
  test_dup2_replaces_target_and_self_dup_is_noop();
  test_close_on_exec_and_descriptor_reuse();
  test_pread_does_not_change_shared_offset_and_close_all();
  test_directory_open_read_and_dup_share_cursor();
  test_directory_cursor_stat_and_independent_open_descriptions();
  test_concurrent_directory_iteration_through_duplicated_descriptors();
  test_directory_fd_rejects_file_io_and_file_fd_rejects_readdir();
  test_empty_directory_symlink_metadata_and_no_follow_open();
  test_close_all_releases_directory_descriptors();
  return 0;
}
