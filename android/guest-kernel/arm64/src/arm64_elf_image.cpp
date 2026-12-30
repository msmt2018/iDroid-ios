// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_image.h"

#include <algorithm>
#include <limits>
#include <new>
#include <utility>

namespace zerodroid::guest::arm64 {

Arm64ElfImage::Arm64ElfImage(
    std::shared_ptr<const std::vector<std::byte>> storage) noexcept
    : storage_(std::move(storage)) {}

std::optional<Arm64ElfImage> Arm64ElfImage::copy_of(
    std::span<const std::byte> bytes, std::string& error,
    std::uint64_t maximum_size) {
  error.clear();
  if (maximum_size == 0 ||
      bytes.size() > maximum_size ||
      bytes.size() > std::numeric_limits<std::size_t>::max()) {
    error = "ELF image is empty-limit invalid or exceeds configured size";
    return std::nullopt;
  }
  try {
    auto storage = std::make_shared<std::vector<std::byte>>(
        bytes.begin(), bytes.end());
    return Arm64ElfImage(std::move(storage));
  } catch (const std::bad_alloc&) {
    error = "Unable to allocate immutable ELF image storage";
    return std::nullopt;
  }
}

std::uint64_t Arm64ElfImage::size() const noexcept {
  return storage_ ? static_cast<std::uint64_t>(storage_->size()) : 0;
}

bool Arm64ElfImage::read_exact(
    std::uint64_t offset, std::span<std::byte> destination,
    std::string& error) const {
  error.clear();
  if (!storage_ || offset > storage_->size() ||
      destination.size() > storage_->size() -
                               static_cast<std::size_t>(offset)) {
    error = "ELF image read exceeds immutable image bounds";
    return false;
  }
  if (!destination.empty()) {
    std::copy_n(storage_->data() + static_cast<std::size_t>(offset),
                destination.size(), destination.data());
  }
  return true;
}

std::span<const std::byte> Arm64ElfImage::bytes() const noexcept {
  if (!storage_) return {};
  return std::span<const std::byte>(storage_->data(), storage_->size());
}

bool Arm64ElfImage::empty() const noexcept {
  return !storage_ || storage_->empty();
}

}  // namespace zerodroid::guest::arm64
