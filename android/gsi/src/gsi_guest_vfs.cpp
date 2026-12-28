// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_vfs.h"

#include <stdexcept>
#include <utility>

namespace zerodroid::gsi {

GsiGuestVfs::GsiGuestVfs(
    std::unique_ptr<GsiGuestFileAccess> file_access)
    : file_access_(std::move(file_access)) {
  if (!file_access_) {
    throw std::invalid_argument("Guest VFS requires a file-access boundary");
  }
}

std::unique_ptr<GsiGuestFileHandle> GsiGuestVfs::open_file_read_only(
    std::string_view guest_absolute_path, std::string& error) const {
  return file_access_->open_read_only(guest_absolute_path, error);
}

std::vector<GsiGuestDirectoryEntry> GsiGuestVfs::list_directory(
    std::string_view guest_absolute_path, std::string& error) const {
  return file_access_->list_directory(guest_absolute_path, error);
}

bool GsiGuestVfs::stat_path(
    std::string_view guest_absolute_path, GsiGuestNodeMetadata& metadata,
    std::string& error) const {
  return file_access_->stat_path(guest_absolute_path, metadata, error);
}

}  // namespace zerodroid::gsi
