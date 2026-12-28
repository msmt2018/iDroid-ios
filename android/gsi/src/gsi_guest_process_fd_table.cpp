// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_process_fd_table.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace zerodroid::gsi {
namespace {

bool has_close_on_exec(GsiGuestFdFlag flags) noexcept {
  return (static_cast<std::uint32_t>(flags) &
          static_cast<std::uint32_t>(GsiGuestFdFlag::kCloseOnExec)) != 0U;
}

bool add_signed_offset(std::uint64_t base, std::int64_t delta,
                       std::uint64_t& result) noexcept {
  if (delta >= 0) {
    const auto increment = static_cast<std::uint64_t>(delta);
    if (increment > std::numeric_limits<std::uint64_t>::max() - base) {
      return false;
    }
    result = base + increment;
    return true;
  }
  const auto decrement =
      static_cast<std::uint64_t>(-(delta + 1)) + static_cast<std::uint64_t>(1);
  if (decrement > base) return false;
  result = base - decrement;
  return true;
}

}  // namespace

GsiGuestProcessFdTable::OpenFileDescription::OpenFileDescription(
    std::shared_ptr<GsiGuestFileHandle> file_handle) noexcept
    : file(std::move(file_handle)) {}

GsiGuestProcessFdTable::OpenFileDescription::OpenFileDescription(
    std::shared_ptr<GsiGuestDirectoryHandle> directory_handle) noexcept
    : directory(std::move(directory_handle)) {}

GsiGuestProcessFdTable::GsiGuestProcessFdTable(
    std::shared_ptr<GsiGuestVfs> vfs, int minimum_descriptor)
    : vfs_(std::move(vfs)), minimum_descriptor_(minimum_descriptor) {
  if (!vfs_) {
    throw std::invalid_argument("Guest process FD table requires a VFS");
  }
  if (minimum_descriptor_ < 0) {
    throw std::invalid_argument("Minimum guest descriptor must be non-negative");
  }
}

GsiGuestProcessFdTable::~GsiGuestProcessFdTable() {
  close_all();
}

int GsiGuestProcessFdTable::allocate_descriptor_locked() const noexcept {
  int candidate = minimum_descriptor_;
  while (descriptors_.contains(candidate)) {
    if (candidate == std::numeric_limits<int>::max()) return -1;
    ++candidate;
  }
  return candidate;
}

bool GsiGuestProcessFdTable::lookup(
    int descriptor, std::shared_ptr<OpenFileDescription>& output,
    std::string& error) const {
  std::lock_guard lock(mutex_);
  const auto found = descriptors_.find(descriptor);
  if (found == descriptors_.end()) {
    error = "Guest file descriptor is not open";
    return false;
  }
  output = found->second.description;
  error.clear();
  return true;
}

int GsiGuestProcessFdTable::open_read_only(
    std::string_view guest_path, GsiGuestFdFlag flags, std::string& error) {
  auto file = vfs_->open_file_read_only(guest_path, error);
  if (!file) return -1;

  std::shared_ptr<GsiGuestFileHandle> shared_file(std::move(file));
  auto description =
      std::make_shared<OpenFileDescription>(std::move(shared_file));

  std::lock_guard lock(mutex_);
  const int descriptor = allocate_descriptor_locked();
  if (descriptor < 0) {
    error = "Guest process exhausted its descriptor number space";
    return -1;
  }
  descriptors_.emplace(
      descriptor, DescriptorEntry{std::move(description),
                                   has_close_on_exec(flags)});
  error.clear();
  return descriptor;
}

int GsiGuestProcessFdTable::open_directory(
    std::string_view guest_path, GsiGuestFdFlag flags, std::string& error) {
  auto directory = vfs_->open_directory(guest_path, error);
  if (!directory) return -1;
  std::shared_ptr<GsiGuestDirectoryHandle> shared_directory(std::move(directory));
  auto description =
      std::make_shared<OpenFileDescription>(std::move(shared_directory));
  std::lock_guard lock(mutex_);
  const int descriptor = allocate_descriptor_locked();
  if (descriptor < 0) {
    error = "Guest process exhausted its descriptor number space";
    return -1;
  }
  descriptors_.emplace(
      descriptor, DescriptorEntry{std::move(description),
                                   has_close_on_exec(flags)});
  error.clear();
  return descriptor;
}

bool GsiGuestProcessFdTable::read_directory(
    int descriptor, std::optional<GsiGuestDirectoryEntry>& entry,
    std::string& error) {
  std::shared_ptr<OpenFileDescription> description;
  if (!lookup(descriptor, description, error)) return false;
  std::lock_guard lock(description->mutex);
  if (!description->directory) {
    error = "Guest descriptor does not refer to a directory";
    return false;
  }
  return description->directory->read_next(entry, error);
}

std::size_t GsiGuestProcessFdTable::read(
    int descriptor, void* destination, std::size_t length,
    std::string& error) {
  std::shared_ptr<OpenFileDescription> description;
  if (!lookup(descriptor, description, error)) return 0;
  if (length != 0 && destination == nullptr) {
    error = "Guest read destination is null";
    return 0;
  }

  std::lock_guard lock(description->mutex);
  if (!description->file) {
    error = "Guest descriptor does not refer to a regular file";
    return 0;
  }
  if (description->offset >= description->file->size() || length == 0) {
    error.clear();
    return 0;
  }
  const auto available = description->file->size() - description->offset;
  const auto count = static_cast<std::size_t>(
      std::min<std::uint64_t>(available, length));
  if (!description->file->read_at(description->offset, destination, count,
                                  error)) {
    return 0;
  }
  description->offset += count;
  return count;
}

std::size_t GsiGuestProcessFdTable::pread(
    int descriptor, void* destination, std::size_t length,
    std::uint64_t offset, std::string& error) {
  std::shared_ptr<OpenFileDescription> description;
  if (!lookup(descriptor, description, error)) return 0;
  if (!description->file) {
    error = "Guest positional read requires a regular file descriptor";
    return 0;
  }
  if (length != 0 && destination == nullptr) {
    error = "Guest positional read destination is null";
    return 0;
  }
  if (offset >= description->file->size() || length == 0) {
    error.clear();
    return 0;
  }
  const auto available = description->file->size() - offset;
  const auto count = static_cast<std::size_t>(
      std::min<std::uint64_t>(available, length));
  if (!description->file->read_at(offset, destination, count, error)) return 0;
  return count;
}

bool GsiGuestProcessFdTable::seek(
    int descriptor, std::int64_t offset, int whence,
    std::uint64_t& result, std::string& error) {
  std::shared_ptr<OpenFileDescription> description;
  if (!lookup(descriptor, description, error)) return false;

  std::lock_guard lock(description->mutex);
  if (!description->file) {
    error = "Seeking a guest directory descriptor is not supported";
    return false;
  }
  std::uint64_t base = 0;
  switch (whence) {
    case 0:  // SEEK_SET
      base = 0;
      break;
    case 1:  // SEEK_CUR
      base = description->offset;
      break;
    case 2:  // SEEK_END
      base = description->file->size();
      break;
    default:
      error = "Unsupported guest seek origin";
      return false;
  }

  std::uint64_t next = 0;
  if (!add_signed_offset(base, offset, next)) {
    error = "Guest seek offset is negative or overflows";
    return false;
  }
  description->offset = next;
  result = next;
  error.clear();
  return true;
}

int GsiGuestProcessFdTable::duplicate(
    int descriptor, GsiGuestFdFlag flags, std::string& error) {
  std::lock_guard lock(mutex_);
  const auto found = descriptors_.find(descriptor);
  if (found == descriptors_.end()) {
    error = "Guest file descriptor is not open";
    return -1;
  }
  const int target = allocate_descriptor_locked();
  if (target < 0) {
    error = "Guest process exhausted its descriptor number space";
    return -1;
  }
  descriptors_.emplace(
      target, DescriptorEntry{found->second.description,
                              has_close_on_exec(flags)});
  error.clear();
  return target;
}

bool GsiGuestProcessFdTable::duplicate_to(
    int source, int target, std::string& error) {
  if (target < 0) {
    error = "Guest target descriptor must be non-negative";
    return false;
  }

  std::lock_guard lock(mutex_);
  const auto found = descriptors_.find(source);
  if (found == descriptors_.end()) {
    error = "Guest source descriptor is not open";
    return false;
  }
  if (source == target) {
    error.clear();
    return true;
  }

  const auto description = found->second.description;
  descriptors_.insert_or_assign(
      target, DescriptorEntry{description, false});
  error.clear();
  return true;
}

bool GsiGuestProcessFdTable::close(int descriptor, std::string& error) {
  std::lock_guard lock(mutex_);
  const auto found = descriptors_.find(descriptor);
  if (found == descriptors_.end()) {
    error = "Guest file descriptor is not open";
    return false;
  }
  descriptors_.erase(found);
  error.clear();
  return true;
}

std::size_t GsiGuestProcessFdTable::close_on_exec() noexcept {
  std::lock_guard lock(mutex_);
  std::size_t closed = 0;
  for (auto iterator = descriptors_.begin(); iterator != descriptors_.end();) {
    if (iterator->second.close_on_exec) {
      iterator = descriptors_.erase(iterator);
      ++closed;
    } else {
      ++iterator;
    }
  }
  return closed;
}

void GsiGuestProcessFdTable::close_all() noexcept {
  std::unordered_map<int, DescriptorEntry> released;
  {
    std::lock_guard lock(mutex_);
    released.swap(descriptors_);
  }
}

bool GsiGuestProcessFdTable::get_stat(
    int descriptor, GsiGuestFdStat& output, std::string& error) const {
  std::shared_ptr<OpenFileDescription> description;
  {
    std::lock_guard lock(mutex_);
    const auto found = descriptors_.find(descriptor);
    if (found == descriptors_.end()) {
      error = "Guest file descriptor is not open";
      return false;
    }
    description = found->second.description;
    output.close_on_exec = found->second.close_on_exec;
  }

  std::lock_guard lock(description->mutex);
  output.descriptor = descriptor;
  if (description->file) {
    output.kind = GsiGuestFdKind::kRegularFile;
    output.offset = description->offset;
    output.size = description->file->size();
    output.directory_entries_read = 0;
  } else {
    output.kind = GsiGuestFdKind::kDirectory;
    output.offset = 0;
    output.size = 0;
    output.directory_entries_read = description->directory->entries_read();
  }
  error.clear();
  return true;
}

std::size_t GsiGuestProcessFdTable::size() const noexcept {
  std::lock_guard lock(mutex_);
  return descriptors_.size();
}

}  // namespace zerodroid::gsi
