// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_guest_address_space.h"

#include <cassert>
#include <cstdint>
#include <elf.h>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace zerodroid::guest::arm64;

class FakeMemoryBackend final : public Arm64GuestMemoryBackend {
 public:
  struct Page final {
    std::uint64_t address;
    std::optional<std::uint64_t> file_offset;
    Arm64GuestPagePermission permissions;
  };

  bool map_page(std::uint64_t address, std::uint64_t,
                std::optional<std::uint64_t> file_offset,
                Arm64GuestPagePermission permissions,
                std::string& error) override {
    if (fail_map_after >= 0 &&
        static_cast<int>(mapped.size()) == fail_map_after) {
      error = "injected map failure";
      return false;
    }
    mapped.push_back(Page{address, file_offset, permissions});
    return true;
  }

  bool zero(std::uint64_t address, std::uint64_t size,
            std::string&) override {
    zeroed.emplace_back(address, size);
    return true;
  }

  bool protect_page(std::uint64_t address, std::uint64_t,
                    Arm64GuestPagePermission permissions,
                    std::string& error) override {
    if (fail_protect_address == address) {
      error = "injected protection failure";
      return false;
    }
    for (auto& page : mapped) {
      if (page.address == address) {
        page.permissions = permissions;
        return true;
      }
    }
    error = "page is not mapped";
    return false;
  }

  void unmap_page(std::uint64_t address, std::uint64_t) noexcept override {
    unmapped.push_back(address);
    for (auto iterator = mapped.begin(); iterator != mapped.end(); ++iterator) {
      if (iterator->address == address) {
        mapped.erase(iterator);
        return;
      }
    }
  }

  int fail_map_after = -1;
  std::uint64_t fail_protect_address = UINT64_MAX;
  std::vector<Page> mapped;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> zeroed;
  std::vector<std::uint64_t> unmapped;
};

Arm64ElfLoadMap make_load_map() {
  Arm64ElfLoadMap map;
  map.page_size = 4096;
  map.entry_point = 0x400100;
  map.pages = {
      {0x400000, 0x1000, Arm64GuestPagePermission::kRead |
                             Arm64GuestPagePermission::kExecute},
      {0x401000, 0x2000, Arm64GuestPagePermission::kRead},
  };
  map.zero_fills = {{0x401800, 0x800}};
  return map;
}

void test_reservation_overlap_and_raii_release() {
  auto backend = std::make_shared<FakeMemoryBackend>();
  Arm64GuestAddressSpace::Config config;
  config.minimum_address = 0x400000;
  config.maximum_address = 0x410000;
  Arm64GuestAddressSpace space(config, backend);
  std::string error;

  {
    auto first = space.reserve_exact(0x400000, 0x3000, error);
    assert(first && error.empty());
    assert(space.reservation_count() == 1);
    assert(!space.reserve_exact(0x401000, 0x1000, error));
    assert(!space.reserve_exact(0x3ff000, 0x1000, error));
  }
  assert(space.reservation_count() == 0);

  auto second = space.reserve_exact(0x400000, 0x1000, error);
  assert(second && error.empty());
}

void test_load_zero_fill_and_protect() {
  auto backend = std::make_shared<FakeMemoryBackend>();
  Arm64GuestAddressSpace::Config config;
  config.minimum_address = 0x400000;
  config.maximum_address = 0x410000;
  Arm64GuestAddressSpace space(config, backend);
  std::string error;

  {
    auto reservation = space.reserve_exact(0x400000, 0x2000, error);
    assert(reservation && error.empty());
    auto map = make_load_map();
    assert(reservation->load(map, error));
    assert(reservation->is_loaded());
    assert(backend->mapped.size() == 2);
    assert(backend->zeroed.size() == 1);
    assert(backend->zeroed[0].first == 0x401800);
    assert(reservation->protect(0x401000, 0x1000,
                                Arm64GuestPagePermission::kRead |
                                    Arm64GuestPagePermission::kWrite,
                                error));
    assert(static_cast<std::uint8_t>(backend->mapped[1].permissions) ==
           (static_cast<std::uint8_t>(Arm64GuestPagePermission::kRead) |
            static_cast<std::uint8_t>(Arm64GuestPagePermission::kWrite)));
    assert(!reservation->protect(0x400000, 0x1000,
                                 Arm64GuestPagePermission::kWrite |
                                     Arm64GuestPagePermission::kExecute,
                                 error));
  }
  assert(backend->mapped.empty());
  assert(backend->unmapped.size() == 2);
  assert(space.reservation_count() == 0);
}

void test_mapping_failure_rolls_back() {
  auto backend = std::make_shared<FakeMemoryBackend>();
  backend->fail_map_after = 1;
  Arm64GuestAddressSpace::Config config;
  config.minimum_address = 0x400000;
  config.maximum_address = 0x410000;
  Arm64GuestAddressSpace space(config, backend);
  std::string error;

  auto reservation = space.reserve_exact(0x400000, 0x2000, error);
  assert(reservation && error.empty());
  assert(!reservation->load(make_load_map(), error));
  assert(!error.empty());
  assert(backend->mapped.empty());
  assert(backend->unmapped.size() == 1);
  assert(!reservation->is_loaded());
}

void test_protection_failure_rolls_back_prior_pages() {
  auto backend = std::make_shared<FakeMemoryBackend>();
  backend->fail_protect_address = 0x401000;
  Arm64GuestAddressSpace::Config config;
  config.minimum_address = 0x400000;
  config.maximum_address = 0x410000;
  Arm64GuestAddressSpace space(config, backend);
  std::string error;

  auto reservation = space.reserve_exact(0x400000, 0x2000, error);
  assert(reservation && error.empty());
  assert(reservation->load(make_load_map(), error));
  assert(!reservation->protect(0x400000, 0x2000,
                               Arm64GuestPagePermission::kRead, error));
  assert(static_cast<std::uint8_t>(backend->mapped[0].permissions) ==
         (static_cast<std::uint8_t>(Arm64GuestPagePermission::kRead) |
          static_cast<std::uint8_t>(Arm64GuestPagePermission::kExecute)));
  assert(static_cast<std::uint8_t>(backend->mapped[1].permissions) ==
         static_cast<std::uint8_t>(Arm64GuestPagePermission::kRead));
}

void test_configuration_and_range_limits() {
  auto backend = std::make_shared<FakeMemoryBackend>();
  Arm64GuestAddressSpace::Config config;
  config.minimum_address = 0x400000;
  config.maximum_address = 0x410000;
  config.maximum_reservations = 1;
  Arm64GuestAddressSpace space(config, backend);
  std::string error;

  auto first = space.reserve_exact(0x400000, 0x1000, error);
  assert(first && error.empty());
  assert(!space.reserve_exact(0x402000, 0x1000, error));
  assert(!space.reserve_exact(0x401001, 0x1000, error));
  assert(!space.reserve_exact(0x40f000, 0x2000, error));
}
}  // namespace

int main() {
  test_reservation_overlap_and_raii_release();
  test_load_zero_fill_and_protect();
  test_mapping_failure_rolls_back();
  test_protection_failure_rolls_back_prior_pages();
  test_configuration_and_range_limits();
  return 0;
}
