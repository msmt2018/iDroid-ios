// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_load_map.h"

#include <cassert>
#include <cstdint>
#include <elf.h>
#include <limits>
#include <string>

namespace {
using namespace zerodroid::guest::arm64;

Arm64ElfLoadPlan make_plan(Arm64ElfImageType type =
                               Arm64ElfImageType::kExecutable) {
  Arm64ElfLoadPlan plan;
  plan.image_type = type;
  plan.entry_point = 0x401000;
  plan.program_header_address = 0x400040;
  plan.has_program_header_address = true;
  plan.load_segments = {
      Arm64ElfSegment{0x1000, 0x400000, 0x1800, 0x2800, 0x1000, PF_R | PF_X},
      Arm64ElfSegment{0x4000, 0x403000, 0x0800, 0x1800, 0x1000, PF_R | PF_W},
  };
  plan.minimum_virtual_address = 0x400000;
  plan.maximum_virtual_address = 0x404800;
  plan.total_memory_size = 0x4000;
  return plan;
}

void test_exec_page_plan_and_bss() {
  auto plan = make_plan();
  std::string error;
  auto map = Arm64ElfLoadMapBuilder::build(plan, error);
  assert(map && error.empty());
  assert(map->load_bias == 0);
  assert(map->entry_point == 0x401000);
  assert(map->program_header_address == 0x400040);
  assert(map->pages.size() == 5);
  assert(map->pages[0].guest_address == 0x400000);
  assert(map->pages[0].file_offset == 0x1000);
  assert(map->zero_fills.size() == 2);
  assert(map->zero_fills[0].guest_address == 0x401800);
  assert(map->zero_fills[0].size == 0x1000);
  assert(map->zero_fills[1].guest_address == 0x403800);
  assert(map->zero_fills[1].size == 0x1000);
}

void test_pie_load_bias() {
  auto plan = make_plan(Arm64ElfImageType::kPositionIndependent);
  Arm64ElfLoadMapConfig config;
  config.load_bias = 0x1000000;
  std::string error;
  auto map = Arm64ElfLoadMapBuilder::build(plan, error, config);
  assert(map && error.empty());
  assert(map->entry_point == 0x1401000);
  assert(map->program_header_address == 0x1400040);
  assert(map->pages.front().guest_address == 0x1400000);

  config.load_bias = 0x1001;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));
  config.load_bias = 0x1000000;
  plan.image_type = Arm64ElfImageType::kExecutable;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));
}

void test_shared_page_permission_merge_and_wx_rejection() {
  Arm64ElfLoadPlan plan;
  plan.entry_point = 0x500100;
  plan.load_segments = {
      Arm64ElfSegment{0x100, 0x500100, 0x700, 0x700, 1, PF_R | PF_X},
      Arm64ElfSegment{0x800, 0x500800, 0x700, 0x700, 1, PF_R},
  };
  std::string error;
  auto map = Arm64ElfLoadMapBuilder::build(plan, error);
  assert(map && error.empty());
  assert(map->pages.size() == 1);
  assert(static_cast<std::uint8_t>(map->pages[0].permissions) ==
         (static_cast<std::uint8_t>(Arm64GuestPagePermission::kRead) |
          static_cast<std::uint8_t>(Arm64GuestPagePermission::kExecute)));

  plan.load_segments[1].flags = PF_R | PF_W;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error));
}

void test_file_backing_conflict() {
  Arm64ElfLoadPlan plan;
  plan.entry_point = 0x600100;
  plan.load_segments = {
      Arm64ElfSegment{0x100, 0x600100, 0x500, 0x500, 1, PF_R | PF_X},
      Arm64ElfSegment{0xA00, 0x600900, 0x500, 0x500, 1, PF_R},
  };
  std::string error;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error));
}

void test_limits_and_invalid_inputs() {
  auto plan = make_plan();
  std::string error;
  Arm64ElfLoadMapConfig config;
  config.maximum_mapped_pages = 2;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));

  config = {};
  config.maximum_virtual_span = 0x1000;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));

  config = {};
  config.page_size = 3000;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));

  config = {};
  config.minimum_guest_address = 0x500000;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));

  plan = make_plan(Arm64ElfImageType::kPositionIndependent);
  config = {};
  config.load_bias = std::numeric_limits<std::uint64_t>::max() - 0xfff;
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));

  plan.load_segments.clear();
  config = {};
  assert(!Arm64ElfLoadMapBuilder::build(plan, error, config));
}
}  // namespace

int main() {
  test_exec_page_plan_and_bss();
  test_pie_load_bias();
  test_shared_page_permission_merge_and_wx_rejection();
  test_file_backing_conflict();
  test_limits_and_invalid_inputs();
  return 0;
}
