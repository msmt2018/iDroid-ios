// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/guest/arm64/arm64_elf_loader.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace zerodroid::guest::arm64 {

enum class Arm64GuestPagePermission : std::uint8_t {
  kNone = 0,
  kRead = 1U << 0U,
  kWrite = 1U << 1U,
  kExecute = 1U << 2U,
};

struct Arm64ElfPageMapping final {
  std::uint64_t guest_address = 0;
  std::optional<std::uint64_t> file_offset;
  Arm64GuestPagePermission permissions = Arm64GuestPagePermission::kNone;
};

struct Arm64ElfZeroFill final {
  std::uint64_t guest_address = 0;
  std::uint64_t size = 0;
};

struct Arm64ElfSegmentMapping final {
  std::uint64_t guest_start = 0;
  std::uint64_t guest_end = 0;
  std::uint64_t file_offset = 0;
  std::uint64_t file_size = 0;
  std::uint64_t memory_size = 0;
  Arm64GuestPagePermission permissions = Arm64GuestPagePermission::kNone;
};

struct Arm64ElfLoadMap final {
  std::uint64_t load_bias = 0;
  std::uint64_t entry_point = 0;
  std::optional<std::uint64_t> program_header_address;
  std::uint64_t page_size = 0;
  std::vector<Arm64ElfPageMapping> pages;
  std::vector<Arm64ElfZeroFill> zero_fills;
  std::vector<Arm64ElfSegmentMapping> segments;
};

struct Arm64ElfLoadMapConfig final {
  std::uint64_t page_size = 4096;
  std::uint64_t load_bias = 0;
  std::uint64_t minimum_guest_address = 0x10000;
  std::uint64_t maximum_guest_address = 0x0000ffffffffffffULL;
  std::uint64_t maximum_mapped_pages = 1ULL * 1024ULL * 1024ULL;
  std::uint64_t maximum_virtual_span = 8ULL * 1024ULL * 1024ULL * 1024ULL;
};

class Arm64ElfLoadMapBuilder final {
 public:
  [[nodiscard]] static std::optional<Arm64ElfLoadMap> build(
      const Arm64ElfLoadPlan& elf, std::string& error,
      Arm64ElfLoadMapConfig config = {});
};

}  // namespace zerodroid::guest::arm64
