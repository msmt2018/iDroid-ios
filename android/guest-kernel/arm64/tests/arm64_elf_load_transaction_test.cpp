// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_load_transaction.h"

#include <cassert>
#include <cstring>
#include <elf.h>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace zerodroid::guest::arm64;

class TestBackend final : public Arm64GuestMemoryBackend {
 public:
  bool map_page(std::uint64_t address, std::uint64_t,
                std::optional<std::uint64_t>,
                Arm64GuestPagePermission permissions,
                std::string&) override {
    pages.push_back({address, permissions});
    return true;
  }
  bool zero(std::uint64_t, std::uint64_t, std::string&) override {
    return true;
  }
  bool protect_page(std::uint64_t address, std::uint64_t,
                    Arm64GuestPagePermission permissions,
                    std::string&) override {
    for (auto& page : pages) {
      if (page.first == address) {
        page.second = permissions;
        return true;
      }
    }
    return false;
  }
  void unmap_page(std::uint64_t address, std::uint64_t) noexcept override {
    for (auto it = pages.begin(); it != pages.end(); ++it) {
      if (it->first == address) {
        pages.erase(it);
        return;
      }
    }
  }
  std::vector<std::pair<std::uint64_t, Arm64GuestPagePermission>> pages;
};

std::vector<std::byte> make_elf() {
  constexpr std::size_t phoff = sizeof(Elf64_Ehdr);
  constexpr std::size_t data = 0x1000;
  std::vector<std::byte> image(data + 16);
  Elf64_Ehdr header{};
  std::memcpy(header.e_ident, ELFMAG, SELFMAG);
  header.e_ident[EI_CLASS] = ELFCLASS64;
  header.e_ident[EI_DATA] = ELFDATA2LSB;
  header.e_ident[EI_VERSION] = EV_CURRENT;
  header.e_type = ET_EXEC;
  header.e_machine = EM_AARCH64;
  header.e_version = EV_CURRENT;
  header.e_entry = 0x400100;
  header.e_phoff = phoff;
  header.e_ehsize = sizeof(header);
  header.e_phentsize = sizeof(Elf64_Phdr);
  header.e_phnum = 1;
  std::memcpy(image.data(), &header, sizeof(header));
  Elf64_Phdr segment{};
  segment.p_type = PT_LOAD;
  segment.p_flags = PF_R | PF_X;
  segment.p_offset = data;
  segment.p_vaddr = 0x400000;
  segment.p_filesz = 16;
  segment.p_memsz = 0x1000;
  segment.p_align = 0x1000;
  std::memcpy(image.data() + phoff, &segment, sizeof(segment));
  return image;
}

void test_image_bounds_and_immutability() {
  auto bytes = make_elf();
  std::string error;
  auto image = Arm64ElfImage::copy_of(bytes, error);
  assert(image && error.empty());
  std::vector<std::byte> header(sizeof(Elf64_Ehdr));
  assert(image->read_exact(0, header, error));
  assert(!image->read_exact(image->size(), header, error));
  bytes[0] = std::byte{0};
  assert(image->bytes()[0] == std::byte{0x7f});
}

void test_transaction_success_and_close() {
  auto backend = std::make_shared<TestBackend>();
  Arm64GuestAddressSpace::Config address_config;
  address_config.minimum_address = 0x400000;
  address_config.maximum_address = 0x410000;
  Arm64GuestAddressSpace address_space(address_config, backend);
  auto bytes = make_elf();
  std::string error;
  auto image = Arm64ElfImage::copy_of(bytes, error);
  assert(image && error.empty());

  Arm64ElfLoadTransaction transaction(address_space);
  Arm64ElfLoadTransactionConfig config;
  assert(transaction.execute(*image, error, config));
  assert(transaction.phase() == Arm64ElfLoadTransactionPhase::kLoaded);
  assert(transaction.guest_base() == 0x400000);
  assert(transaction.guest_size() == 0x1000);
  assert(backend->pages.size() == 1);
  transaction.close();
  assert(transaction.phase() == Arm64ElfLoadTransactionPhase::kClosed);
  assert(backend->pages.empty());
  assert(address_space.reservation_count() == 0);
}

void test_parse_failure_is_terminal_and_releases_reservation() {
  auto backend = std::make_shared<TestBackend>();
  Arm64GuestAddressSpace address_space({}, backend);
  std::vector<std::byte> invalid(8);
  std::string error;
  auto image = Arm64ElfImage::copy_of(invalid, error);
  assert(image && error.empty());
  Arm64ElfLoadTransaction transaction(address_space);
  assert(!transaction.execute(*image, error));
  assert(transaction.phase() == Arm64ElfLoadTransactionPhase::kFailed);
  assert(address_space.reservation_count() == 0);
  assert(!error.empty());
}

void test_page_size_contract_failure() {
  auto backend = std::make_shared<TestBackend>();
  Arm64GuestAddressSpace address_space({}, backend);
  auto bytes = make_elf();
  std::string error;
  auto image = Arm64ElfImage::copy_of(bytes, error);
  assert(image);
  Arm64ElfLoadTransaction transaction(address_space);
  Arm64ElfLoadTransactionConfig config;
  config.load_map.page_size = 8192;
  assert(!transaction.execute(*image, error, config));
  assert(transaction.phase() == Arm64ElfLoadTransactionPhase::kFailed);
  assert(address_space.reservation_count() == 0);
}
}  // namespace

int main() {
  test_image_bounds_and_immutability();
  test_transaction_success_and_close();
  test_parse_failure_is_terminal_and_releases_reservation();
  test_page_size_contract_failure();
  return 0;
}
