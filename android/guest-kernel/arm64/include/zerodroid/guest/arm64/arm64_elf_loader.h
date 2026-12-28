// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace zerodroid::guest::arm64 {

enum class Arm64ElfImageType {
  kExecutable,
  kPositionIndependent,
};

struct Arm64ElfSegment final {
  std::uint64_t file_offset = 0;
  std::uint64_t virtual_address = 0;
  std::uint64_t file_size = 0;
  std::uint64_t memory_size = 0;
  std::uint64_t alignment = 0;
  std::uint32_t flags = 0;
};

struct Arm64ElfLoadPlan final {
  Arm64ElfImageType image_type = Arm64ElfImageType::kExecutable;
  std::uint64_t entry_point = 0;
  std::uint64_t program_header_address = 0;
  bool has_program_header_address = false;
  std::uint16_t program_header_entry_size = 0;
  std::uint16_t program_header_count = 0;
  std::optional<std::string> interpreter;
  std::vector<Arm64ElfSegment> load_segments;
  std::uint64_t minimum_virtual_address = 0;
  std::uint64_t maximum_virtual_address = 0;
  std::uint64_t total_memory_size = 0;
};

struct Arm64ElfLimits final {
  std::size_t maximum_program_headers = 128;
  std::size_t maximum_load_segments = 32;
  std::size_t maximum_interpreter_bytes = 4096;
  std::uint64_t maximum_segment_memory = 2ULL * 1024ULL * 1024ULL * 1024ULL;
  std::uint64_t maximum_total_memory = 4ULL * 1024ULL * 1024ULL * 1024ULL;
  std::uint64_t maximum_virtual_span = 8ULL * 1024ULL * 1024ULL * 1024ULL;
};

class Arm64ElfLoader final {
 public:
  [[nodiscard]] static std::optional<Arm64ElfLoadPlan> parse(
      std::span<const std::byte> image, std::string& error,
      Arm64ElfLimits limits = {});
};

}  // namespace zerodroid::guest::arm64
