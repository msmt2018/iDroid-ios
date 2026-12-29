// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_load_map.h"

#include <algorithm>
#include <elf.h>
#include <limits>
#include <map>
#include <utility>

namespace zerodroid::guest::arm64 {
namespace {

constexpr std::uint8_t kRead = 1U << 0U;
constexpr std::uint8_t kWrite = 1U << 1U;
constexpr std::uint8_t kExecute = 1U << 2U;

bool is_power_of_two(std::uint64_t value) noexcept {
  return value != 0 && (value & (value - 1U)) == 0;
}

bool add_fits(std::uint64_t left, std::uint64_t right,
              std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
  result = left + right;
  return true;
}

bool align_up(std::uint64_t value, std::uint64_t alignment,
              std::uint64_t& result) noexcept {
  const std::uint64_t mask = alignment - 1U;
  if (value > std::numeric_limits<std::uint64_t>::max() - mask) return false;
  result = (value + mask) & ~mask;
  return true;
}

Arm64GuestPagePermission to_permission(std::uint32_t flags) noexcept {
  std::uint8_t value = 0;
  if ((flags & PF_R) != 0U) value |= kRead;
  if ((flags & PF_W) != 0U) value |= kWrite;
  if ((flags & PF_X) != 0U) value |= kExecute;
  return static_cast<Arm64GuestPagePermission>(value);
}

std::uint8_t permission_bits(Arm64GuestPagePermission value) noexcept {
  return static_cast<std::uint8_t>(value);
}

}  // namespace

std::optional<Arm64ElfLoadMap> Arm64ElfLoadMapBuilder::build(
    const Arm64ElfLoadPlan& elf, std::string& error,
    Arm64ElfLoadMapConfig config) {
  error.clear();
  if (!is_power_of_two(config.page_size) ||
      config.minimum_guest_address >= config.maximum_guest_address ||
      config.maximum_mapped_pages == 0 ||
      config.maximum_virtual_span == 0) {
    error = "ELF load-map configuration is invalid";
    return std::nullopt;
  }
  if (elf.load_segments.empty()) {
    error = "ELF load plan contains no loadable segments";
    return std::nullopt;
  }
  if (elf.image_type == Arm64ElfImageType::kExecutable &&
      config.load_bias != 0) {
    error = "ET_EXEC load bias must be zero";
    return std::nullopt;
  }
  if ((config.load_bias & (config.page_size - 1U)) != 0U) {
    error = "ELF load bias is not page aligned";
    return std::nullopt;
  }

  Arm64ElfLoadMap result;
  result.load_bias = config.load_bias;
  result.page_size = config.page_size;
  if (!add_fits(elf.entry_point, config.load_bias, result.entry_point)) {
    error = "ELF entry point overflows after applying load bias";
    return std::nullopt;
  }
  if (elf.has_program_header_address) {
    std::uint64_t address = 0;
    if (!add_fits(elf.program_header_address, config.load_bias, address)) {
      error = "ELF program-header address overflows after applying load bias";
      return std::nullopt;
    }
    result.program_header_address = address;
  }

  std::map<std::uint64_t, Arm64ElfPageMapping> pages;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> segment_ranges;
  segment_ranges.reserve(elf.load_segments.size());
  std::uint64_t lowest_page = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t highest_page_end = 0;
  std::uint64_t required_bias_alignment = config.page_size;
  bool entry_is_executable = false;

  for (const auto& segment : elf.load_segments) {
    if (segment.memory_size == 0 || segment.file_size > segment.memory_size ||
        (segment.alignment > 1 && !is_power_of_two(segment.alignment)) ||
        segment.file_size >
            std::numeric_limits<std::uint64_t>::max() - segment.file_offset) {
      error = "ELF load segment has invalid size, alignment, or file range";
      return std::nullopt;
    }
    required_bias_alignment =
        std::max(required_bias_alignment, segment.alignment);
    if ((config.load_bias & (required_bias_alignment - 1U)) != 0U) {
      error = "ELF load bias violates a segment alignment requirement";
      return std::nullopt;
    }

    std::uint64_t guest_start = 0;
    std::uint64_t guest_end = 0;
    if (!add_fits(segment.virtual_address, config.load_bias, guest_start) ||
        !add_fits(guest_start, segment.memory_size, guest_end)) {
      error = "ELF segment address overflows after applying load bias";
      return std::nullopt;
    }
    if (guest_start < config.minimum_guest_address ||
        guest_end > config.maximum_guest_address ||
        guest_end <= guest_start) {
      error = "ELF segment lies outside the configured guest address range";
      return std::nullopt;
    }
    for (const auto& range : segment_ranges) {
      if (guest_start < range.second && range.first < guest_end) {
        error = "ELF load plan contains overlapping segment memory ranges";
        return std::nullopt;
      }
    }
    segment_ranges.emplace_back(guest_start, guest_end);

    if ((segment.file_offset & (config.page_size - 1U)) !=
        (guest_start & (config.page_size - 1U))) {
      error = "ELF segment file offset and virtual address are not page congruent";
      return std::nullopt;
    }

    const std::uint64_t page_start =
        guest_start & ~(config.page_size - 1U);
    std::uint64_t page_end = 0;
    if (!align_up(guest_end, config.page_size, page_end) ||
        page_end > config.maximum_guest_address) {
      error = "ELF segment page range overflows guest address bounds";
      return std::nullopt;
    }
    const std::uint64_t leading_bytes = guest_start - page_start;
    if (segment.file_offset < leading_bytes) {
      error = "ELF segment aligned file offset underflows";
      return std::nullopt;
    }
    const std::uint64_t aligned_file_offset =
        segment.file_offset - leading_bytes;
    std::uint64_t file_end = 0;
    if (!add_fits(guest_start, segment.file_size, file_end)) {
      error = "ELF segment file-backed virtual range overflows";
      return std::nullopt;
    }

    const auto permission = to_permission(segment.flags);
    const std::uint8_t permission_value = permission_bits(permission);
    if ((permission_value & (kWrite | kExecute)) == (kWrite | kExecute)) {
      error = "ELF segment requests writable-executable guest pages";
      return std::nullopt;
    }

    result.segments.push_back(Arm64ElfSegmentMapping{
        guest_start, guest_end, segment.file_offset, segment.file_size,
        segment.memory_size, permission});

    if (result.entry_point >= guest_start && result.entry_point < guest_end &&
        (permission_value & kExecute) != 0U) {
      entry_is_executable = true;
    }

    if (segment.file_size < segment.memory_size) {
      std::uint64_t zero_start = 0;
      if (!add_fits(guest_start, segment.file_size, zero_start)) {
        error = "ELF BSS start address overflows";
        return std::nullopt;
      }
      result.zero_fills.push_back(
          Arm64ElfZeroFill{zero_start, segment.memory_size - segment.file_size});
    }

    lowest_page = std::min(lowest_page, page_start);
    highest_page_end = std::max(highest_page_end, page_end);
    if (highest_page_end - lowest_page > config.maximum_virtual_span) {
      error = "ELF mapped virtual span exceeds configured limit";
      return std::nullopt;
    }

    for (std::uint64_t page_address = page_start;
         page_address < page_end;) {
      std::uint64_t page_address_end = 0;
      if (!add_fits(page_address, config.page_size, page_address_end)) {
        error = "ELF page address overflows";
        return std::nullopt;
      }
      const bool page_has_file_bytes =
          page_address < file_end && page_address_end > guest_start;
      std::optional<std::uint64_t> page_file_offset;
      if (page_has_file_bytes) {
        const std::uint64_t delta = page_address - page_start;
        std::uint64_t offset = 0;
        if (!add_fits(aligned_file_offset, delta, offset)) {
          error = "ELF page file offset overflows";
          return std::nullopt;
        }
        page_file_offset = offset;
      }

      auto [iterator, inserted] = pages.try_emplace(
          page_address,
          Arm64ElfPageMapping{page_address, page_file_offset, permission});
      if (!inserted) {
        auto& existing = iterator->second;
        if (existing.file_offset && page_file_offset &&
            *existing.file_offset != *page_file_offset) {
          error = "ELF segments map different file offsets onto one guest page";
          return std::nullopt;
        }
        if (!existing.file_offset && page_file_offset) {
          existing.file_offset = page_file_offset;
        }
        const std::uint8_t merged =
            permission_bits(existing.permissions) | permission_value;
        if ((merged & (kWrite | kExecute)) == (kWrite | kExecute)) {
          error = "ELF shared page permissions would create a W+X mapping";
          return std::nullopt;
        }
        existing.permissions =
            static_cast<Arm64GuestPagePermission>(merged);
      }
      if (pages.size() > config.maximum_mapped_pages) {
        error = "ELF mapped page count exceeds configured limit";
        return std::nullopt;
      }
      page_address = page_address_end;
    }
  }

  if (!entry_is_executable) {
    error = "ELF entry point is not covered by an executable mapped segment";
    return std::nullopt;
  }

  result.pages.reserve(pages.size());
  for (auto& [address, mapping] : pages) {
    static_cast<void>(address);
    result.pages.push_back(std::move(mapping));
  }
  std::sort(result.zero_fills.begin(), result.zero_fills.end(),
            [](const auto& left, const auto& right) {
              return left.guest_address < right.guest_address;
            });
  error.clear();
  return result;
}

}  // namespace zerodroid::guest::arm64
