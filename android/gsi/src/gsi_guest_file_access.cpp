// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_file_access.h"

#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace zerodroid::gsi {
namespace {

void close_fd(int& fd) noexcept {
  if (fd >= 0) {
    const int value = fd;
    fd = -1;
    static_cast<void>(::close(value));
  }
}

bool valid_component(std::string_view component) noexcept {
  return !component.empty() && component != "." && component != ".." &&
         component.find('/') == std::string_view::npos &&
         component.find('\\') == std::string_view::npos &&
         component.find('\0') == std::string_view::npos;
}

bool split_relative_path(std::string_view path,
                         std::vector<std::string_view>& components,
                         std::string& error) {
  if (path.empty()) {
    error = "Guest path identifies a partition root, not a regular file";
    return false;
  }
  std::size_t begin = 0;
  while (begin < path.size()) {
    const auto separator = path.find('/', begin);
    const auto end = separator == std::string_view::npos ? path.size() : separator;
    const auto component = path.substr(begin, end - begin);
    if (!valid_component(component)) {
      error = "Guest file path contains an invalid component";
      return false;
    }
    components.push_back(component);
    if (separator == std::string_view::npos) break;
    begin = separator + 1;
    if (begin == path.size()) {
      error = "Guest file path has a trailing separator";
      return false;
    }
  }
  if (components.empty()) {
    error = "Guest file path has no components";
    return false;
  }
  return true;
}

int duplicate_cloexec(int fd) noexcept {
#ifdef F_DUPFD_CLOEXEC
  return ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
#else
  const int copy = ::dup(fd);
  if (copy < 0) return -1;
  const int flags = ::fcntl(copy, F_GETFD);
  if (flags < 0 || ::fcntl(copy, F_SETFD, flags | FD_CLOEXEC) < 0) {
    const int saved_errno = errno;
    ::close(copy);
    errno = saved_errno;
    return -1;
  }
  return copy;
#endif
}

}  // namespace

GsiGuestFileHandle::GsiGuestFileHandle(int fd, std::uint64_t size) noexcept
    : fd_(fd), size_(size) {}

GsiGuestFileHandle::~GsiGuestFileHandle() {
  close_fd(fd_);
}

GsiGuestFileHandle::GsiGuestFileHandle(GsiGuestFileHandle&& other) noexcept
    : fd_(other.fd_), size_(other.size_) {
  other.fd_ = -1;
  other.size_ = 0;
}

GsiGuestFileHandle& GsiGuestFileHandle::operator=(
    GsiGuestFileHandle&& other) noexcept {
  if (this != &other) {
    close_fd(fd_);
    fd_ = other.fd_;
    size_ = other.size_;
    other.fd_ = -1;
    other.size_ = 0;
  }
  return *this;
}

std::uint64_t GsiGuestFileHandle::size() const noexcept {
  return size_;
}

bool GsiGuestFileHandle::valid() const noexcept {
  return fd_ >= 0;
}

bool GsiGuestFileHandle::read_at(std::uint64_t offset, void* destination,
                                 std::size_t length,
                                 std::string& error) const {
  if (fd_ < 0) {
    error = "Guest file handle is closed";
    return false;
  }
  if (length != 0 && destination == nullptr) {
    error = "Guest file read destination is null";
    return false;
  }
  if (offset > size_ || length > size_ - offset) {
    error = "Guest file read exceeds the file size";
    return false;
  }
  if (offset > static_cast<std::uint64_t>(
                   std::numeric_limits<off_t>::max())) {
    error = "Guest file offset exceeds the platform limit";
    return false;
  }

  auto* output = static_cast<unsigned char*>(destination);
  std::size_t completed = 0;
  while (completed < length) {
    const auto remaining = length - completed;
    const auto maximum = static_cast<std::size_t>(
        std::numeric_limits<ssize_t>::max());
    const auto request = remaining < maximum ? remaining : maximum;
    const auto position = offset + completed;
    if (position > static_cast<std::uint64_t>(
                       std::numeric_limits<off_t>::max())) {
      error = "Guest file read position exceeds the platform limit";
      return false;
    }
    const ssize_t count =
        ::pread(fd_, output + completed, request, static_cast<off_t>(position));
    if (count < 0) {
      if (errno == EINTR) continue;
      error = "Guest file read failed";
      return false;
    }
    if (count == 0) {
      error = "Guest file was truncated while being read";
      return false;
    }
    completed += static_cast<std::size_t>(count);
  }
  error.clear();
  return true;
}

GsiGuestDirectoryHandle::GsiGuestDirectoryHandle(void* directory) noexcept
    : directory_(directory) {}

GsiGuestDirectoryHandle::~GsiGuestDirectoryHandle() {
  if (directory_ != nullptr) {
    static_cast<void>(::closedir(static_cast<DIR*>(directory_)));
    directory_ = nullptr;
  }
}

bool GsiGuestDirectoryHandle::valid() const noexcept {
  return directory_ != nullptr;
}

std::size_t GsiGuestDirectoryHandle::entries_read() const {
  std::lock_guard lock(mutex_);
  return entries_read_;
}

bool GsiGuestDirectoryHandle::read_next(
    std::optional<GsiGuestDirectoryEntry>& output, std::string& error) {
  std::lock_guard lock(mutex_);
  output.reset();
  if (directory_ == nullptr) {
    error = "Guest directory handle is closed";
    return false;
  }
  constexpr std::size_t kMaximumDirectoryEntries = 65536;
  DIR* directory = static_cast<DIR*>(directory_);
  for (;;) {
    errno = 0;
    dirent* item = ::readdir(directory);
    if (item == nullptr) {
      if (errno != 0) {
        error = "Guest directory enumeration failed";
        return false;
      }
      error.clear();
      return true;
    }
    const std::string_view name(item->d_name);
    if (name == "." || name == "..") continue;
    if (!valid_component(name) || name.size() > 255) {
      error = "Guest directory contains an invalid entry name";
      return false;
    }
    if (entries_read_ >= kMaximumDirectoryEntries) {
      error = "Guest directory exceeds the entry count limit";
      return false;
    }
    struct stat metadata {};
    if (::fstatat(::dirfd(directory), item->d_name, &metadata,
                  AT_SYMLINK_NOFOLLOW) != 0) {
      error = "Unable to inspect guest directory entry without following links";
      return false;
    }
    GsiGuestDirectoryEntryType type = GsiGuestDirectoryEntryType::kOther;
    if (S_ISREG(metadata.st_mode)) type = GsiGuestDirectoryEntryType::kRegularFile;
    else if (S_ISDIR(metadata.st_mode)) type = GsiGuestDirectoryEntryType::kDirectory;
    else if (S_ISLNK(metadata.st_mode)) type = GsiGuestDirectoryEntryType::kSymbolicLink;
    const std::uint64_t size = metadata.st_size < 0
        ? 0U : static_cast<std::uint64_t>(metadata.st_size);
    output = GsiGuestDirectoryEntry{std::string(name), type, size};
    ++entries_read_;
    error.clear();
    return true;
  }
}

GsiGuestFileAccess::Root::~Root() {
  close_fd(fd);
}

GsiGuestFileAccess::Root::Root(Root&& other) noexcept : fd(other.fd) {
  other.fd = -1;
}

GsiGuestFileAccess::Root& GsiGuestFileAccess::Root::operator=(
    Root&& other) noexcept {
  if (this != &other) {
    close_fd(fd);
    fd = other.fd;
    other.fd = -1;
  }
  return *this;
}

std::unique_ptr<GsiGuestFileAccess> GsiGuestFileAccess::create(
    GsiGuestMountNamespace guest_namespace,
    const std::vector<GsiGuestPartitionRoot>& partition_roots,
    std::string& error) {
  if (partition_roots.size() != guest_namespace.partition_count()) {
    error = "Partition root descriptor count does not match the mount namespace";
    return nullptr;
  }

  auto result = std::make_unique<GsiGuestFileAccess>();
  result->namespace_ = std::move(guest_namespace);
  for (const auto& root : partition_roots) {
    if (root.directory_fd < 0 ||
        !result->namespace_.contains_partition(root.partition_name)) {
      error = "Partition root descriptor is invalid or not mounted";
      return nullptr;
    }
    if (result->roots_.find(root.partition_name) != result->roots_.end()) {
      error = "Duplicate partition root descriptor";
      return nullptr;
    }

    const int duplicate = duplicate_cloexec(root.directory_fd);
    if (duplicate < 0) {
      error = "Unable to duplicate partition root descriptor";
      return nullptr;
    }
    struct stat metadata {};
    if (::fstat(duplicate, &metadata) != 0 || !S_ISDIR(metadata.st_mode)) {
      const int saved_errno = errno;
      int descriptor = duplicate;
      close_fd(descriptor);
      errno = saved_errno;
      error = "Partition root descriptor is not a directory";
      return nullptr;
    }
    result->roots_.emplace(root.partition_name, Root(duplicate));
  }

  for (const auto& root : result->namespace_.partition_count() == 0
                              ? std::vector<GsiGuestPartitionRoot>{}
                              : partition_roots) {
    if (!result->roots_.contains(root.partition_name)) {
      error = "A mounted partition has no root descriptor";
      return nullptr;
    }
  }
  error.clear();
  return result;
}

std::unique_ptr<GsiGuestFileHandle> GsiGuestFileAccess::open_read_only(
    std::string_view guest_absolute_path, std::string& error) const {
  const auto resolved = namespace_.resolve(guest_absolute_path, error);
  if (!resolved) return nullptr;

  const auto root = roots_.find(resolved->partition_name);
  if (root == roots_.end() || root->second.fd < 0) {
    error = "Guest partition root descriptor is unavailable";
    return nullptr;
  }

  std::vector<std::string_view> components;
  if (!split_relative_path(resolved->relative_path, components, error)) {
    return nullptr;
  }

  int current = duplicate_cloexec(root->second.fd);
  if (current < 0) {
    error = "Unable to duplicate guest partition root";
    return nullptr;
  }

  for (std::size_t index = 0; index < components.size(); ++index) {
    const bool final_component = index + 1 == components.size();
    const std::string component(components[index]);
    const int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK |
                      (final_component ? 0 : O_DIRECTORY);
    const int next = ::openat(current, component.c_str(), flags);
    const int open_error = errno;
    close_fd(current);
    if (next < 0) {
      errno = open_error;
      error = open_error == ELOOP
                  ? "Guest file path contains a symbolic link"
                  : "Unable to open guest file beneath its partition root";
      return nullptr;
    }
    current = next;
  }

  struct stat metadata {};
  if (::fstat(current, &metadata) != 0 || !S_ISREG(metadata.st_mode)) {
    close_fd(current);
    error = "Guest file target is not a regular file";
    return nullptr;
  }
  if (metadata.st_size < 0) {
    close_fd(current);
    error = "Guest file has a negative size";
    return nullptr;
  }

  error.clear();
  try {
    return std::make_unique<GsiGuestFileHandle>(
        current, static_cast<std::uint64_t>(metadata.st_size));
  } catch (...) {
    close_fd(current);
    throw;
  }
}

std::unique_ptr<GsiGuestDirectoryHandle> GsiGuestFileAccess::open_directory(
    std::string_view guest_absolute_path, std::string& error) const {
  const auto resolved = namespace_.resolve(guest_absolute_path, error);
  if (!resolved) return nullptr;
  const auto root = roots_.find(resolved->partition_name);
  if (root == roots_.end() || root->second.fd < 0) {
    error = "Guest partition root descriptor is unavailable";
    return nullptr;
  }
  int current = duplicate_cloexec(root->second.fd);
  if (current < 0) {
    error = "Unable to duplicate guest partition root";
    return nullptr;
  }
  if (!resolved->relative_path.empty()) {
    std::vector<std::string_view> components;
    if (!split_relative_path(resolved->relative_path, components, error)) {
      close_fd(current);
      return nullptr;
    }
    for (const auto component_view : components) {
      const std::string component(component_view);
      const int next = ::openat(current, component.c_str(),
          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
      const int open_error = errno;
      close_fd(current);
      if (next < 0) {
        errno = open_error;
        error = open_error == ELOOP
            ? "Guest directory path contains a symbolic link"
            : "Unable to open guest directory beneath its partition root";
        return nullptr;
      }
      current = next;
    }
  }
  DIR* directory = ::fdopendir(current);
  if (directory == nullptr) {
    close_fd(current);
    error = "Unable to open guest directory stream";
    return nullptr;
  }
  current = -1;
  try {
    auto result = std::make_unique<GsiGuestDirectoryHandle>(directory);
    error.clear();
    return result;
  } catch (...) {
    static_cast<void>(::closedir(directory));
    throw;
  }
}

std::vector<GsiGuestDirectoryEntry> GsiGuestFileAccess::list_directory(
    std::string_view guest_absolute_path, std::string& error) const {
  auto directory = open_directory(guest_absolute_path, error);
  if (!directory) return {};
  std::vector<GsiGuestDirectoryEntry> entries;
  for (;;) {
    std::optional<GsiGuestDirectoryEntry> entry;
    if (!directory->read_next(entry, error)) return {};
    if (!entry) break;
    entries.push_back(std::move(*entry));
  }
  std::sort(entries.begin(), entries.end(),
            [](const auto& left, const auto& right) {
              return left.name < right.name;
            });
  error.clear();
  return entries;
}

bool GsiGuestFileAccess::stat_path(
    std::string_view guest_absolute_path, GsiGuestNodeMetadata& output,
    std::string& error) const {
  GsiGuestNodeLookup lookup;
  if (!stat_path_with_parent(guest_absolute_path, lookup, error)) return false;
  output = lookup.metadata;
  return true;
}

bool GsiGuestFileAccess::stat_path_with_parent(
    std::string_view guest_absolute_path, GsiGuestNodeLookup& lookup,
    std::string& error) const {
  const auto resolved = namespace_.resolve(guest_absolute_path, error);
  if (!resolved) return false;
  const auto root = roots_.find(resolved->partition_name);
  if (root == roots_.end() || root->second.fd < 0) {
    error = "Guest partition root descriptor is unavailable";
    return false;
  }
  struct stat native_metadata {};
  GsiGuestNodeLookup result;
  if (resolved->relative_path.empty()) {
    if (::fstat(root->second.fd, &native_metadata) != 0) {
      error = "Unable to inspect guest partition root";
      return false;
    }
  } else {
    std::vector<std::string_view> components;
    if (!split_relative_path(resolved->relative_path, components, error)) return false;
    int parent = duplicate_cloexec(root->second.fd);
    if (parent < 0) {
      error = "Unable to duplicate guest partition root";
      return false;
    }
    for (std::size_t index = 0; index + 1 < components.size(); ++index) {
      const std::string component(components[index]);
      const int next = ::openat(parent, component.c_str(),
          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
      const int open_error = errno;
      close_fd(parent);
      if (next < 0) {
        errno = open_error;
        error = open_error == ELOOP
                    ? "Guest metadata path contains a symbolic link"
                    : "Unable to resolve guest metadata parent directory";
        return false;
      }
      parent = next;
    }
    struct stat parent_metadata {};
    if (::fstat(parent, &parent_metadata) != 0) {
      close_fd(parent);
      error = "Unable to inspect guest metadata parent directory";
      return false;
    }
    result.parent = GsiGuestParentIdentity{
        static_cast<std::uint64_t>(parent_metadata.st_dev),
        static_cast<std::uint64_t>(parent_metadata.st_ino)};
    result.name = std::string(components.back());
    const int status = ::fstatat(parent, result.name.c_str(), &native_metadata,
                                 AT_SYMLINK_NOFOLLOW);
    close_fd(parent);
    if (status != 0) {
      error = "Unable to inspect guest node without following symbolic links";
      return false;
    }
  }
  GsiGuestDirectoryEntryType type = GsiGuestDirectoryEntryType::kOther;
  if (S_ISREG(native_metadata.st_mode)) type = GsiGuestDirectoryEntryType::kRegularFile;
  else if (S_ISDIR(native_metadata.st_mode)) type = GsiGuestDirectoryEntryType::kDirectory;
  else if (S_ISLNK(native_metadata.st_mode)) type = GsiGuestDirectoryEntryType::kSymbolicLink;
  result.metadata.type = type;
  result.metadata.device = static_cast<std::uint64_t>(native_metadata.st_dev);
  result.metadata.inode = static_cast<std::uint64_t>(native_metadata.st_ino);
  result.metadata.mode = static_cast<std::uint32_t>(native_metadata.st_mode);
  result.metadata.user_id = static_cast<std::uint32_t>(native_metadata.st_uid);
  result.metadata.group_id = static_cast<std::uint32_t>(native_metadata.st_gid);
  result.metadata.link_count = static_cast<std::uint64_t>(native_metadata.st_nlink);
  result.metadata.size = native_metadata.st_size < 0 ? 0U : static_cast<std::uint64_t>(native_metadata.st_size);
  result.metadata.modified_seconds = static_cast<std::int64_t>(native_metadata.st_mtime);
  lookup = std::move(result);
  error.clear();
  return true;
}

std::size_t GsiGuestFileAccess::partition_count() const noexcept {
  return roots_.size();
}

}  // namespace zerodroid::gsi
