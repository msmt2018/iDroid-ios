// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/guest/arm64/arm64_elf_image.h"
#include "zerodroid/guest/arm64/arm64_elf_load_map.h"
#include "zerodroid/guest/arm64/arm64_guest_address_space.h"

#include <optional>
#include <string>

namespace zerodroid::guest::arm64 {

enum class Arm64ElfLoadTransactionPhase {
  kIdle,
  kParsed,
  kPlanned,
  kReserved,
  kLoaded,
  kFailed,
  kClosed,
};

struct Arm64ElfLoadTransactionConfig final {
  Arm64ElfLimits elf_limits{};
  Arm64ElfLoadMapConfig load_map{};
};

class Arm64ElfLoadTransaction final {
 public:
  explicit Arm64ElfLoadTransaction(Arm64GuestAddressSpace& address_space);

  Arm64ElfLoadTransaction(const Arm64ElfLoadTransaction&) = delete;
  Arm64ElfLoadTransaction& operator=(const Arm64ElfLoadTransaction&) = delete;
  Arm64ElfLoadTransaction(Arm64ElfLoadTransaction&&) noexcept = default;
  Arm64ElfLoadTransaction& operator=(Arm64ElfLoadTransaction&&) noexcept = default;
  ~Arm64ElfLoadTransaction() = default;

  [[nodiscard]] bool execute(
      const Arm64ElfImage& image, std::string& error,
      Arm64ElfLoadTransactionConfig config = {});
  void close() noexcept;

  [[nodiscard]] Arm64ElfLoadTransactionPhase phase() const noexcept;
  [[nodiscard]] const std::optional<Arm64ElfLoadPlan>& elf_plan() const noexcept;
  [[nodiscard]] const std::optional<Arm64ElfLoadMap>& load_map() const noexcept;
  [[nodiscard]] std::uint64_t guest_base() const noexcept;
  [[nodiscard]] std::uint64_t guest_size() const noexcept;

 private:
  void fail() noexcept;

  Arm64GuestAddressSpace* address_space_;
  std::optional<Arm64ElfLoadPlan> elf_plan_;
  std::optional<Arm64ElfLoadMap> load_map_;
  std::optional<Arm64GuestAddressSpace::Reservation> reservation_;
  Arm64ElfLoadTransactionPhase phase_ =
      Arm64ElfLoadTransactionPhase::kIdle;
};

}  // namespace zerodroid::guest::arm64
