// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_loader.h"

#include <algorithm>
#include <cstring>
#include <elf.h>
#include <limits>

namespace zerodroid::guest::arm64 {
namespace {

bool range_fits(std::uint64_t offset, std::uint64_t length,
                std::uint64_t total) noexcept {
  return offset <= total && length <= total - offset;
}

bool add_fits(std::uint64_t left, std::uint64_t right,
              std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
  result = left + right;
  return true;
}

bool is_power_of_two(std::uint64_t value) noexcept {
  return value != 0 && (value & (value - 1U)) == 0;
}

bool contains(std::uint64_t start, std::uint64_t end,
              std::uint64_t value) noexcept {
  return value >= start && value < end;
}

struct ExplicitProgramHeader final {
  std::uint64_t file_offset = 0;
  std::uint64_t virtual_address = 0;
  std::uint64_t file_size = 0;
  std::uint64_t memory_size = 0;
};

}  // namespace

std::optional<Arm64ElfLoadPlan> Arm64ElfLoader::parse(
    std::span<const std::byte> image, std::string& error,
    Arm64ElfLimits limits) {
  error.clear();
  if (limits.maximum_program_headers == 0 ||
      limits.maximum_load_segments == 0 ||
      limits.maximum_interpreter_bytes < 2 ||
      limits.maximum_segment_memory == 0 ||
      limits.maximum_total_memory == 0 ||
      limits.maximum_virtual_span == 0) {
    error = "ARM64 ELF loader limits are invalid";
    return std::nullopt;
  }
  if (image.size() < sizeof(Elf64_Ehdr)) {
    error = "ELF image is shorter than its ELF64 header";
    return std::nullopt;
  }

  Elf64_Ehdr header{};
  std::memcpy(&header, image.data(), sizeof(header));
  if (std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
      header.e_ident[EI_CLASS] != ELFCLASS64 ||
      header.e_ident[EI_DATA] != ELFDATA2LSB ||
      header.e_ident[EI_VERSION] != EV_CURRENT ||
      header.e_version != EV_CURRENT) {
    error = "Guest image is not a supported little-endian ELF64 image";
    return std::nullopt;
  }
  if (header.e_machine != EM_AARCH64) {
    error = "Guest ELF machine is not AArch64";
    return std::nullopt;
  }
  if (header.e_type != ET_EXEC && header.e_type != ET_DYN) {
    error = "Guest ELF type must be ET_EXEC or ET_DYN";
    return std::nullopt;
  }
  if (header.e_ehsize != sizeof(Elf64_Ehdr) ||
      header.e_phentsize != sizeof(Elf64_Phdr) ||
      header.e_phnum == 0 ||
      header.e_phnum > limits.maximum_program_headers) {
    error = "Guest ELF program-header layout is invalid or exceeds limits";
    return std::nullopt;
  }

  const std::uint64_t program_header_bytes =
      static_cast<std::uint64_t>(header.e_phnum) * sizeof(Elf64_Phdr);
  if (!range_fits(header.e_phoff, program_header_bytes, image.size())) {
    error = "Guest ELF program-header table is outside the image";
    return std::nullopt;
  }

  Arm64ElfLoadPlan plan;
  plan.image_type = header.e_type == ET_DYN
      ? Arm64ElfImageType::kPositionIndependent
      : Arm64ElfImageType::kExecutable;
  plan.entry_point = header.e_entry;
  plan.program_header_entry_size = header.e_phentsize;
  plan.program_header_count = header.e_phnum;

  std::uint64_t total_memory = 0;
  std::uint64_t minimum_address = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t maximum_address = 0;
  bool entry_is_executable = false;
  bool saw_interpreter = false;
  std::optional<ExplicitProgramHeader> explicit_phdr;

  for (std::uint16_t index = 0; index < header.e_phnum; ++index) {
    const std::uint64_t offset =
        header.e_phoff + static_cast<std::uint64_t>(index) * sizeof(Elf64_Phdr);
    Elf64_Phdr program{};
    std::memcpy(&program, image.data() + static_cast<std::size_t>(offset),
                sizeof(program));

    if (program.p_type == PT_PHDR) {
      std::uint64_t phdr_memory_end = 0;
      if (explicit_phdr ||
          program.p_offset != header.e_phoff ||
          program.p_filesz < program_header_bytes ||
          program.p_filesz > program.p_memsz ||
          program.p_memsz < program_header_bytes ||
          !range_fits(program.p_offset, program.p_filesz, image.size()) ||
          !add_fits(program.p_vaddr, program.p_memsz, phdr_memory_end)) {
        error = "Guest ELF PT_PHDR segment has invalid file or memory bounds";
        return std::nullopt;
      }
      explicit_phdr = ExplicitProgramHeader{
          program.p_offset, program.p_vaddr, program.p_filesz, program.p_memsz};
      continue;
    }
    if (program.p_type == PT_INTERP) {
      if (saw_interpreter || program.p_filesz < 2 ||
          program.p_filesz > limits.maximum_interpreter_bytes ||
          !range_fits(program.p_offset, program.p_filesz, image.size())) {
        error = "Guest ELF interpreter segment is duplicated or invalid";
        return std::nullopt;
      }
      const char* value = reinterpret_cast<const char*>(
          image.data() + static_cast<std::size_t>(program.p_offset));
      const std::size_t length = static_cast<std::size_t>(program.p_filesz);
      if (value[length - 1] != '\0' ||
          std::memchr(value, '\0', length - 1) != nullptr || value[0] != '/') {
        error = "Guest ELF interpreter path is not an absolute NUL-terminated string";
        return std::nullopt;
      }
      plan.interpreter = std::string(value, length - 1);
      saw_interpreter = true;
      continue;
    }
    if (program.p_type != PT_LOAD) continue;

    if (plan.load_segments.size() >= limits.maximum_load_segments ||
        program.p_filesz > program.p_memsz ||
        program.p_memsz > limits.maximum_segment_memory ||
        !range_fits(program.p_offset, program.p_filesz, image.size())) {
      error = "Guest ELF load segment exceeds limits or has invalid file bounds";
      return std::nullopt;
    }
    if ((program.p_flags & (PF_W | PF_X)) == (PF_W | PF_X)) {
      error = "Guest ELF writable-executable load segments are rejected";
      return std::nullopt;
    }
    if (program.p_align > 1 &&
        (!is_power_of_two(program.p_align) ||
         (program.p_offset % program.p_align) !=
             (program.p_vaddr % program.p_align))) {
      error = "Guest ELF load segment alignment is invalid";
      return std::nullopt;
    }

    std::uint64_t segment_end = 0;
    if (!add_fits(program.p_vaddr, program.p_memsz, segment_end)) {
      error = "Guest ELF virtual address range overflows";
      return std::nullopt;
    }
    if (program.p_memsz == 0) continue;
    if (total_memory > limits.maximum_total_memory ||
        program.p_memsz > limits.maximum_total_memory - total_memory) {
      error = "Guest ELF total memory requirement exceeds configured limit";
      return std::nullopt;
    }

    total_memory += program.p_memsz;
    minimum_address = std::min(minimum_address, program.p_vaddr);
    maximum_address = std::max(maximum_address, segment_end);
    if ((program.p_flags & PF_X) != 0U &&
        contains(program.p_vaddr, segment_end, header.e_entry)) {
      entry_is_executable = true;
    }
    plan.load_segments.push_back(Arm64ElfSegment{
        program.p_offset, program.p_vaddr, program.p_filesz,
        program.p_memsz, program.p_align, program.p_flags});
  }

  if (plan.load_segments.empty()) {
    error = "Guest ELF contains no non-empty PT_LOAD segments";
    return std::nullopt;
  }
  if (!entry_is_executable) {
    error = "Guest ELF entry point is not inside an executable load segment";
    return std::nullopt;
  }
  if (maximum_address < minimum_address ||
      maximum_address - minimum_address > limits.maximum_virtual_span) {
    error = "Guest ELF virtual address span exceeds configured limit";
    return std::nullopt;
  }

  std::sort(plan.load_segments.begin(), plan.load_segments.end(),
            [](const auto& left, const auto& right) {
              return left.virtual_address < right.virtual_address;
            });
  for (std::size_t index = 1; index < plan.load_segments.size(); ++index) {
    const auto& previous = plan.load_segments[index - 1];
    const auto& current = plan.load_segments[index];
    std::uint64_t previous_end = 0;
    if (!add_fits(previous.virtual_address, previous.memory_size,
                  previous_end) ||
        current.virtual_address < previous_end) {
      error = "Guest ELF load segments overlap in virtual memory";
      return std::nullopt;
    }
  }

  if (explicit_phdr) {
    bool mapped = false;
    for (const auto& segment : plan.load_segments) {
      if (explicit_phdr->file_offset < segment.file_offset) continue;
      const std::uint64_t relative_offset =
          explicit_phdr->file_offset - segment.file_offset;
      std::uint64_t expected_address = 0;
      std::uint64_t mapped_memory_end = 0;
      std::uint64_t phdr_memory_end = 0;
      if (!add_fits(segment.virtual_address, relative_offset,
                    expected_address) ||
          !add_fits(segment.virtual_address, segment.memory_size,
                    mapped_memory_end) ||
          !add_fits(explicit_phdr->virtual_address,
                    explicit_phdr->memory_size, phdr_memory_end)) {
        continue;
      }
      const bool file_backed =
          range_fits(relative_offset, explicit_phdr->file_size,
                     segment.file_size);
      const bool memory_backed =
          explicit_phdr->virtual_address >= segment.virtual_address &&
          phdr_memory_end <= mapped_memory_end;
      if (file_backed && memory_backed &&
          expected_address == explicit_phdr->virtual_address) {
        mapped = true;
        break;
      }
    }
    if (!mapped) {
      error = "Guest ELF PT_PHDR is not consistently covered by a PT_LOAD mapping";
      return std::nullopt;
    }
    plan.program_header_address = explicit_phdr->virtual_address;
    plan.has_program_header_address = true;
  } else {
    for (const auto& segment : plan.load_segments) {
      if (header.e_phoff < segment.file_offset) continue;
      const std::uint64_t relative_offset = header.e_phoff - segment.file_offset;
      if (!range_fits(relative_offset, program_header_bytes, segment.file_size)) {
        continue;
      }
      std::uint64_t address = 0;
      if (!add_fits(segment.virtual_address, relative_offset, address)) {
        error = "Guest ELF program-header virtual address overflows";
        return std::nullopt;
      }
      plan.program_header_address = address;
      plan.has_program_header_address = true;
      break;
    }
  }

  plan.minimum_virtual_address = minimum_address;
  plan.maximum_virtual_address = maximum_address;
  plan.total_memory_size = total_memory;
  error.clear();
  return plan;
}

}  // namespace zerodroid::guest::arm64
