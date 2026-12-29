// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/guest/arm64/arm64_elf_load_map.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace zerodroid::guest::arm64 {

[[nodiscard]] constexpr Arm64GuestPagePermission operator|(
    Arm64GuestPagePermission left,
    Arm64GuestPagePermission right) noexcept {
  return static_cast<Arm64GuestPagePermission>(
      static_cast<std::uint8_t>(left) | static_cast<std::uint8_t>(right));
}

class Arm64GuestMemoryBackend {
 public:
  virtual ~Arm64GuestMemoryBackend() = default;

  [[nodiscard]] virtual bool map_page(
      std::uint64_t guest_address, std::uint64_t page_size,
      std::optional<std::uint64_t> file_offset,
      Arm64GuestPagePermission permissions, std::string& error) = 0;

  [[nodiscard]] virtual bool zero(
      std::uint64_t guest_address, std::uint64_t size,
      std::string& error) = 0;

  [[nodiscard]] virtual bool protect_page(
      std::uint64_t guest_address, std::uint64_t page_size,
      Arm64GuestPagePermission permissions, std::string& error) = 0;

  virtual void unmap_page(std::uint64_t guest_address,
                          std::uint64_t page_size) noexcept = 0;
};

class Arm64GuestAddressSpace final {
 private:
  struct State;

 public:
  struct Config final {
    std::uint64_t minimum_address = 0x10000;
    std::uint64_t maximum_address = 0x0000ffffffffffffULL;
    std::uint64_t page_size = 4096;
    std::uint64_t maximum_reservations = 4096;
  };

  class Reservation final {
   public:
    Reservation() noexcept = default;
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;
    Reservation(Reservation&& other) noexcept;
    Reservation& operator=(Reservation&& other) noexcept;
    ~Reservation();

    [[nodiscard]] bool load(const Arm64ElfLoadMap& load_map,
                            std::string& error);
    [[nodiscard]] bool protect(std::uint64_t guest_address,
                               std::uint64_t size,
                               Arm64GuestPagePermission permissions,
                               std::string& error);
    void close() noexcept;

    [[nodiscard]] std::uint64_t guest_address() const noexcept;
    [[nodiscard]] std::uint64_t size() const noexcept;
    [[nodiscard]] bool is_loaded() const noexcept;

   private:
    friend class Arm64GuestAddressSpace;

    struct MappedPage final {
      std::uint64_t address = 0;
      Arm64GuestPagePermission permissions =
          Arm64GuestPagePermission::kNone;
    };

    Reservation(std::shared_ptr<State> state, std::uint64_t address,
                std::uint64_t size) noexcept;

    void rollback_mappings() noexcept;

    std::shared_ptr<State> state_;
    std::uint64_t address_ = 0;
    std::uint64_t size_ = 0;
    std::vector<MappedPage> mapped_pages_;
    bool loaded_ = false;
  };

  Arm64GuestAddressSpace(Config config,
                         std::shared_ptr<Arm64GuestMemoryBackend> backend);

  Arm64GuestAddressSpace(const Arm64GuestAddressSpace&) = delete;
  Arm64GuestAddressSpace& operator=(const Arm64GuestAddressSpace&) = delete;

  [[nodiscard]] std::optional<Reservation> reserve_exact(
      std::uint64_t guest_address, std::uint64_t size, std::string& error);

  [[nodiscard]] std::uint64_t page_size() const noexcept;
  [[nodiscard]] std::size_t reservation_count() const noexcept;

 private:
  std::shared_ptr<State> state_;
};

}  // namespace zerodroid::guest::arm64
