// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_guest_address_space.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

namespace zerodroid::guest::arm64 {
namespace {

constexpr std::uint8_t kRead =
    static_cast<std::uint8_t>(Arm64GuestPagePermission::kRead);
constexpr std::uint8_t kWrite =
    static_cast<std::uint8_t>(Arm64GuestPagePermission::kWrite);
constexpr std::uint8_t kExecute =
    static_cast<std::uint8_t>(Arm64GuestPagePermission::kExecute);
constexpr std::uint8_t kKnownPermissions = kRead | kWrite | kExecute;

bool is_power_of_two(std::uint64_t value) noexcept {
  return value != 0 && (value & (value - 1U)) == 0;
}

bool add_fits(std::uint64_t left, std::uint64_t right,
              std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
  result = left + right;
  return true;
}

std::uint8_t permission_bits(Arm64GuestPagePermission permissions) noexcept {
  return static_cast<std::uint8_t>(permissions);
}

bool is_valid_permissions(Arm64GuestPagePermission permissions) noexcept {
  const std::uint8_t bits = permission_bits(permissions);
  return (bits & static_cast<std::uint8_t>(~kKnownPermissions)) == 0U;
}

bool is_wx(Arm64GuestPagePermission permissions) noexcept {
  const std::uint8_t bits = permission_bits(permissions);
  return (bits & (kWrite | kExecute)) == (kWrite | kExecute);
}

}  // namespace

struct Arm64GuestAddressSpace::State final {
  Config config;
  std::shared_ptr<Arm64GuestMemoryBackend> backend;
  mutable std::mutex mutex;
  std::map<std::uint64_t, std::uint64_t> reservations;

  State(Config value, std::shared_ptr<Arm64GuestMemoryBackend> memory_backend)
      : config(value), backend(std::move(memory_backend)) {}
};

Arm64GuestAddressSpace::Reservation::Reservation(
    std::shared_ptr<State> state, std::uint64_t address,
    std::uint64_t size) noexcept
    : state_(std::move(state)), address_(address), size_(size) {}

Arm64GuestAddressSpace::Reservation::Reservation(
    Reservation&& other) noexcept
    : state_(std::move(other.state_)),
      address_(std::exchange(other.address_, 0)),
      size_(std::exchange(other.size_, 0)),
      mapped_pages_(std::move(other.mapped_pages_)),
      loaded_(std::exchange(other.loaded_, false)) {}

Arm64GuestAddressSpace::Reservation&
Arm64GuestAddressSpace::Reservation::operator=(Reservation&& other) noexcept {
  if (this == &other) return *this;
  close();
  state_ = std::move(other.state_);
  address_ = std::exchange(other.address_, 0);
  size_ = std::exchange(other.size_, 0);
  mapped_pages_ = std::move(other.mapped_pages_);
  loaded_ = std::exchange(other.loaded_, false);
  return *this;
}

Arm64GuestAddressSpace::Reservation::~Reservation() {
  close();
}

void Arm64GuestAddressSpace::Reservation::rollback_mappings() noexcept {
  if (!state_) return;
  for (auto iterator = mapped_pages_.rbegin();
       iterator != mapped_pages_.rend(); ++iterator) {
    state_->backend->unmap_page(iterator->address, state_->config.page_size);
  }
  mapped_pages_.clear();
  loaded_ = false;
}

bool Arm64GuestAddressSpace::Reservation::load(
    const Arm64ElfLoadMap& load_map, std::string& error) {
  error.clear();
  if (!state_ || loaded_) {
    error = "Guest address reservation is invalid or already loaded";
    return false;
  }
  if (load_map.page_size != state_->config.page_size ||
      load_map.pages.empty()) {
    error = "ELF load map page size is incompatible or contains no pages";
    return false;
  }

  std::uint64_t reservation_end = 0;
  if (!add_fits(address_, size_, reservation_end)) {
    error = "Guest reservation range overflows";
    return false;
  }

  std::uint64_t previous_page = 0;
  bool first_page = true;
  bool entry_is_executable = false;
  for (const auto& page : load_map.pages) {
    std::uint64_t page_end = 0;
    if ((page.guest_address & (state_->config.page_size - 1U)) != 0U ||
        !add_fits(page.guest_address, state_->config.page_size, page_end) ||
        page.guest_address < address_ || page_end > reservation_end ||
        (!first_page && page.guest_address <= previous_page) ||
        !is_valid_permissions(page.permissions) || is_wx(page.permissions) ||
        (page.file_offset &&
         ((*page.file_offset & (state_->config.page_size - 1U)) != 0U))) {
      error = "ELF page mapping is invalid, unaligned, out of range, or W+X";
      return false;
    }
    if (load_map.entry_point >= page.guest_address &&
        load_map.entry_point < page_end &&
        (permission_bits(page.permissions) & kExecute) != 0U) {
      entry_is_executable = true;
    }
    first_page = false;
    previous_page = page.guest_address;
  }
  if (!entry_is_executable) {
    error = "ELF entry point is not covered by an executable mapped page";
    return false;
  }

  for (const auto& zero_fill : load_map.zero_fills) {
    std::uint64_t zero_end = 0;
    if (zero_fill.size == 0 ||
        !add_fits(zero_fill.guest_address, zero_fill.size, zero_end) ||
        zero_fill.guest_address < address_ || zero_end > reservation_end) {
      error = "ELF zero-fill range is invalid or outside its reservation";
      return false;
    }
    const std::uint64_t first_page_address =
        zero_fill.guest_address & ~(state_->config.page_size - 1U);
    if (zero_end > std::numeric_limits<std::uint64_t>::max() -
                       (state_->config.page_size - 1U)) {
      error = "ELF zero-fill page range overflows";
      return false;
    }
    const std::uint64_t rounded_zero_end =
        (zero_end + state_->config.page_size - 1U) &
        ~(state_->config.page_size - 1U);
    for (std::uint64_t page_address = first_page_address;
         page_address < rounded_zero_end;
         page_address += state_->config.page_size) {
      const auto page = std::lower_bound(
          load_map.pages.begin(), load_map.pages.end(), page_address,
          [](const Arm64ElfPageMapping& candidate, std::uint64_t address) {
            return candidate.guest_address < address;
          });
      if (page == load_map.pages.end() ||
          page->guest_address != page_address) {
        error = "ELF zero-fill range crosses an unmapped page";
        return false;
      }
    }
  }

  mapped_pages_.reserve(load_map.pages.size());
  const auto staging_permissions =
      Arm64GuestPagePermission::kRead | Arm64GuestPagePermission::kWrite;
  for (const auto& page : load_map.pages) {
    if (!state_->backend->map_page(
            page.guest_address, state_->config.page_size, page.file_offset,
            staging_permissions, error)) {
      rollback_mappings();
      if (error.empty()) error = "Guest backend failed to map an ELF staging page";
      return false;
    }
    mapped_pages_.push_back(
        MappedPage{page.guest_address, staging_permissions});
  }

  for (const auto& zero_fill : load_map.zero_fills) {
    if (!state_->backend->zero(zero_fill.guest_address, zero_fill.size,
                               error)) {
      rollback_mappings();
      if (error.empty()) error = "Guest backend failed to zero an ELF range";
      return false;
    }
  }

  for (std::size_t index = 0; index < load_map.pages.size(); ++index) {
    const auto& page = load_map.pages[index];
    if (page.permissions == staging_permissions) continue;
    if (!state_->backend->protect_page(page.guest_address,
                                       state_->config.page_size,
                                       page.permissions, error)) {
      rollback_mappings();
      if (error.empty()) error = "Guest backend failed to apply final ELF permissions";
      return false;
    }
    mapped_pages_[index].permissions = page.permissions;
  }

  loaded_ = true;
  error.clear();
  return true;
}

bool Arm64GuestAddressSpace::Reservation::protect(
    std::uint64_t guest_address, std::uint64_t size,
    Arm64GuestPagePermission permissions, std::string& error) {
  error.clear();
  if (!state_ || !loaded_ || size == 0 ||
      !is_valid_permissions(permissions) || is_wx(permissions) ||
      (guest_address & (state_->config.page_size - 1U)) != 0U ||
      (size & (state_->config.page_size - 1U)) != 0U) {
    error = "Guest protection request is invalid";
    return false;
  }

  std::uint64_t end = 0;
  std::uint64_t reservation_end = 0;
  if (!add_fits(guest_address, size, end) ||
      !add_fits(address_, size_, reservation_end) ||
      guest_address < address_ || end > reservation_end) {
    error = "Guest protection range is outside its reservation";
    return false;
  }

  const std::uint64_t page_count = size / state_->config.page_size;
  if (page_count > std::numeric_limits<std::size_t>::max()) {
    error = "Guest protection page count exceeds host container limits";
    return false;
  }
  std::vector<std::size_t> changed;
  changed.reserve(static_cast<std::size_t>(page_count));
  for (std::uint64_t page_address = guest_address; page_address < end;) {
    auto iterator = std::lower_bound(
        mapped_pages_.begin(), mapped_pages_.end(), page_address,
        [](const MappedPage& page, std::uint64_t address) {
          return page.address < address;
        });
    if (iterator == mapped_pages_.end() || iterator->address != page_address) {
      error = "Guest protection range contains an unmapped page";
      break;
    }
    const std::size_t index =
        static_cast<std::size_t>(iterator - mapped_pages_.begin());
    if (!state_->backend->protect_page(page_address,
                                       state_->config.page_size, permissions,
                                       error)) {
      if (error.empty()) error = "Guest backend failed to change page protection";
      break;
    }
    changed.push_back(index);
    page_address += state_->config.page_size;
  }

  if (!error.empty()) {
    for (auto iterator = changed.rbegin(); iterator != changed.rend();
         ++iterator) {
      auto& page = mapped_pages_[*iterator];
      std::string rollback_error;
      static_cast<void>(state_->backend->protect_page(
          page.address, state_->config.page_size, page.permissions,
          rollback_error));
    }
    return false;
  }

  for (const std::size_t index : changed) {
    mapped_pages_[index].permissions = permissions;
  }
  return true;
}

void Arm64GuestAddressSpace::Reservation::close() noexcept {
  if (!state_) return;
  rollback_mappings();
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto iterator = state_->reservations.find(address_);
    if (iterator != state_->reservations.end() && iterator->second == size_) {
      state_->reservations.erase(iterator);
    }
  }
  state_.reset();
  address_ = 0;
  size_ = 0;
}

std::uint64_t Arm64GuestAddressSpace::Reservation::guest_address() const noexcept {
  return address_;
}

std::uint64_t Arm64GuestAddressSpace::Reservation::size() const noexcept {
  return size_;
}

bool Arm64GuestAddressSpace::Reservation::is_loaded() const noexcept {
  return loaded_;
}

Arm64GuestAddressSpace::Arm64GuestAddressSpace(
    Config config, std::shared_ptr<Arm64GuestMemoryBackend> backend) {
  if (!is_power_of_two(config.page_size) ||
      config.minimum_address >= config.maximum_address ||
      (config.minimum_address & (config.page_size - 1U)) != 0U ||
      (config.maximum_address & (config.page_size - 1U)) != 0U ||
      config.maximum_reservations == 0 || !backend) {
    throw std::invalid_argument("Guest address-space configuration is invalid");
  }
  state_ = std::make_shared<State>(config, std::move(backend));
}

std::optional<Arm64GuestAddressSpace::Reservation>
Arm64GuestAddressSpace::reserve_exact(std::uint64_t guest_address,
                                      std::uint64_t size,
                                      std::string& error) {
  error.clear();
  std::uint64_t end = 0;
  if (size == 0 ||
      (guest_address & (state_->config.page_size - 1U)) != 0U ||
      (size & (state_->config.page_size - 1U)) != 0U ||
      !add_fits(guest_address, size, end) ||
      guest_address < state_->config.minimum_address ||
      end > state_->config.maximum_address) {
    error = "Guest reservation range is invalid or outside configured bounds";
    return std::nullopt;
  }

  std::lock_guard<std::mutex> lock(state_->mutex);
  if (state_->reservations.size() >=
      state_->config.maximum_reservations) {
    error = "Guest address-space reservation limit reached";
    return std::nullopt;
  }

  auto next = state_->reservations.lower_bound(guest_address);
  if (next != state_->reservations.end() && next->first < end) {
    error = "Guest reservation overlaps an existing reservation";
    return std::nullopt;
  }
  if (next != state_->reservations.begin()) {
    const auto previous = std::prev(next);
    std::uint64_t previous_end = 0;
    if (!add_fits(previous->first, previous->second, previous_end) ||
        previous_end > guest_address) {
      error = "Guest reservation overlaps an existing reservation";
      return std::nullopt;
    }
  }

  state_->reservations.emplace(guest_address, size);
  error.clear();
  return Reservation(state_, guest_address, size);
}

std::uint64_t Arm64GuestAddressSpace::page_size() const noexcept {
  return state_->config.page_size;
}

std::size_t Arm64GuestAddressSpace::reservation_count() const noexcept {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->reservations.size();
}

}  // namespace zerodroid::guest::arm64
