// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_load_transaction.h"

#include "zerodroid/guest/arm64/arm64_elf_loader.h"

#include <limits>
#include <utility>

namespace zerodroid::guest::arm64 {
namespace {

bool add_fits(std::uint64_t left, std::uint64_t right,
              std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
  result = left + right;
  return true;
}

}  // namespace

Arm64ElfLoadTransaction::Arm64ElfLoadTransaction(
    Arm64GuestAddressSpace& address_space)
    : address_space_(&address_space) {}

bool Arm64ElfLoadTransaction::execute(
    const Arm64ElfImage& image, std::string& error,
    Arm64ElfLoadTransactionConfig config) {
  error.clear();
  if (phase_ != Arm64ElfLoadTransactionPhase::kIdle ||
      address_space_ == nullptr || image.empty()) {
    error = "ELF load transaction is not idle or image is empty";
    return false;
  }

  elf_plan_ = Arm64ElfLoader::parse(image.bytes(), error, config.elf_limits);
  if (!elf_plan_) {
    fail();
    return false;
  }
  phase_ = Arm64ElfLoadTransactionPhase::kParsed;

  if (config.load_map.page_size != address_space_->page_size()) {
    error = "ELF load-map page size does not match guest address space";
    fail();
    return false;
  }
  load_map_ = Arm64ElfLoadMapBuilder::build(*elf_plan_, error,
                                             config.load_map);
  if (!load_map_) {
    fail();
    return false;
  }
  phase_ = Arm64ElfLoadTransactionPhase::kPlanned;

  if (load_map_->pages.empty()) {
    error = "ELF load map contains no mapped pages";
    fail();
    return false;
  }
  const std::uint64_t base = load_map_->pages.front().guest_address;
  std::uint64_t end = base;
  for (const auto& page : load_map_->pages) {
    std::uint64_t page_end = 0;
    if (!add_fits(page.guest_address, load_map_->page_size, page_end)) {
      error = "ELF mapped page range overflows";
      fail();
      return false;
    }
    if (page.guest_address < base) {
      error = "ELF load map pages are not ordered";
      fail();
      return false;
    }
    if (page_end > end) end = page_end;
  }
  if (end <= base) {
    error = "ELF reservation range is empty";
    fail();
    return false;
  }

  reservation_ = address_space_->reserve_exact(base, end - base, error);
  if (!reservation_) {
    fail();
    return false;
  }
  phase_ = Arm64ElfLoadTransactionPhase::kReserved;

  if (!reservation_->load(*load_map_, error)) {
    reservation_->close();
    reservation_.reset();
    fail();
    return false;
  }
  phase_ = Arm64ElfLoadTransactionPhase::kLoaded;
  return true;
}

void Arm64ElfLoadTransaction::close() noexcept {
  if (reservation_) {
    reservation_->close();
    reservation_.reset();
  }
  load_map_.reset();
  elf_plan_.reset();
  phase_ = Arm64ElfLoadTransactionPhase::kClosed;
}

Arm64ElfLoadTransactionPhase Arm64ElfLoadTransaction::phase() const noexcept {
  return phase_;
}

const std::optional<Arm64ElfLoadPlan>&
Arm64ElfLoadTransaction::elf_plan() const noexcept {
  return elf_plan_;
}

const std::optional<Arm64ElfLoadMap>&
Arm64ElfLoadTransaction::load_map() const noexcept {
  return load_map_;
}

std::uint64_t Arm64ElfLoadTransaction::guest_base() const noexcept {
  return reservation_ ? reservation_->guest_address() : 0;
}

std::uint64_t Arm64ElfLoadTransaction::guest_size() const noexcept {
  return reservation_ ? reservation_->size() : 0;
}

void Arm64ElfLoadTransaction::fail() noexcept {
  if (reservation_) {
    reservation_->close();
    reservation_.reset();
  }
  load_map_.reset();
  elf_plan_.reset();
  phase_ = Arm64ElfLoadTransactionPhase::kFailed;
}

}  // namespace zerodroid::guest::arm64
