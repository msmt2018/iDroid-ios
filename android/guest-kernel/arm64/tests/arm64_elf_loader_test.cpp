// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_loader.h"

#include <cassert>
#include <cstring>
#include <elf.h>
#include <string>
#include <vector>

namespace {
using zerodroid::guest::arm64::Arm64ElfImageType;
using zerodroid::guest::arm64::Arm64ElfLoader;

std::vector<std::byte> make_elf(std::uint16_t type = ET_EXEC) {
  constexpr std::size_t kHeaderOffset = sizeof(Elf64_Ehdr);
  constexpr std::size_t kProgramOffset = kHeaderOffset;
  constexpr std::size_t kPayloadOffset = 0x1000;
  std::vector<std::byte> image(kPayloadOffset + 16);
  Elf64_Ehdr header{};
  std::memcpy(header.e_ident, ELFMAG, SELFMAG);
  header.e_ident[EI_CLASS] = ELFCLASS64;
  header.e_ident[EI_DATA] = ELFDATA2LSB;
  header.e_ident[EI_VERSION] = EV_CURRENT;
  header.e_type = type;
  header.e_machine = EM_AARCH64;
  header.e_version = EV_CURRENT;
  header.e_entry = 0x400000;
  header.e_phoff = kProgramOffset;
  header.e_ehsize = sizeof(Elf64_Ehdr);
  header.e_phentsize = sizeof(Elf64_Phdr);
  header.e_phnum = 1;
  std::memcpy(image.data(), &header, sizeof(header));

  Elf64_Phdr program{};
  program.p_type = PT_LOAD;
  program.p_flags = PF_R | PF_X;
  program.p_offset = kPayloadOffset;
  program.p_vaddr = 0x400000;
  program.p_filesz = 16;
  program.p_memsz = 32;
  program.p_align = 0x1000;
  std::memcpy(image.data() + kProgramOffset, &program, sizeof(program));
  return image;
}

void test_parses_arm64_executable_load_plan() {
  auto image = make_elf();
  std::string error;
  const auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan.has_value());
  assert(error.empty());
  assert(plan->image_type == Arm64ElfImageType::kExecutable);
  assert(plan->entry_point == 0x400000);
  assert(plan->load_segments.size() == 1);
  assert(plan->load_segments.front().file_offset == 0x1000);
  assert(plan->load_segments.front().file_size == 16);
  assert(plan->load_segments.front().memory_size == 32);
  assert(plan->total_memory_size == 32);
}

void test_accepts_position_independent_executable() {
  auto image = make_elf(ET_DYN);
  std::string error;
  const auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan.has_value());
  assert(plan->image_type == Arm64ElfImageType::kPositionIndependent);
}

void test_rejects_non_arm64_and_truncated_header() {
  auto image = make_elf();
  Elf64_Ehdr header{};
  std::memcpy(&header, image.data(), sizeof(header));
  header.e_machine = EM_X86_64;
  std::memcpy(image.data(), &header, sizeof(header));
  std::string error;
  assert(!Arm64ElfLoader::parse(image, error).has_value());
  assert(!error.empty());
  assert(!Arm64ElfLoader::parse(
      std::span<const std::byte>(image.data(), 8), error).has_value());
}

void test_rejects_writable_executable_segment() {
  auto image = make_elf();
  Elf64_Phdr program{};
  std::memcpy(&program, image.data() + sizeof(Elf64_Ehdr), sizeof(program));
  program.p_flags |= PF_W;
  std::memcpy(image.data() + sizeof(Elf64_Ehdr), &program, sizeof(program));
  std::string error;
  assert(!Arm64ElfLoader::parse(image, error).has_value());
  assert(!error.empty());
}

void test_rejects_segment_outside_file_and_entry_outside_executable() {
  auto image = make_elf();
  Elf64_Phdr program{};
  std::memcpy(&program, image.data() + sizeof(Elf64_Ehdr), sizeof(program));
  program.p_offset = image.size() - 4;
  program.p_filesz = 16;
  std::memcpy(image.data() + sizeof(Elf64_Ehdr), &program, sizeof(program));
  std::string error;
  assert(!Arm64ElfLoader::parse(image, error).has_value());

  image = make_elf();
  Elf64_Ehdr header{};
  std::memcpy(&header, image.data(), sizeof(header));
  header.e_entry = 0x500000;
  std::memcpy(image.data(), &header, sizeof(header));
  assert(!Arm64ElfLoader::parse(image, error).has_value());
}


void test_parses_and_rejects_interpreter_paths() {
  auto image = make_elf();
  const std::string interpreter = "/system/bin/linker64";
  const std::size_t interpreter_offset = image.size();
  image.resize(interpreter_offset + interpreter.size() + 1);
  std::memcpy(image.data() + interpreter_offset, interpreter.c_str(),
              interpreter.size() + 1);

  Elf64_Ehdr header{};
  std::memcpy(&header, image.data(), sizeof(header));
  header.e_phnum = 2;
  std::memcpy(image.data(), &header, sizeof(header));
  Elf64_Phdr program{};
  program.p_type = PT_INTERP;
  program.p_offset = interpreter_offset;
  program.p_filesz = interpreter.size() + 1;
  std::memcpy(image.data() + sizeof(Elf64_Ehdr) + sizeof(Elf64_Phdr),
              &program, sizeof(program));

  std::string error;
  const auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan.has_value());
  assert(plan->interpreter.has_value());
  assert(*plan->interpreter == interpreter);

  image[interpreter_offset + interpreter.size()] = static_cast<std::byte>('x');
  assert(!Arm64ElfLoader::parse(image, error).has_value());
}

void test_rejects_overlapping_load_segments() {
  auto image = make_elf();
  image.resize(0x2010);
  Elf64_Ehdr header{};
  std::memcpy(&header, image.data(), sizeof(header));
  header.e_phnum = 2;
  std::memcpy(image.data(), &header, sizeof(header));
  Elf64_Phdr first{};
  std::memcpy(&first, image.data() + sizeof(Elf64_Ehdr), sizeof(first));
  Elf64_Phdr second = first;
  second.p_offset = 0x2000;
  second.p_vaddr = 0x400010;
  second.p_align = 1;
  second.p_filesz = 16;
  second.p_memsz = 32;
  std::memcpy(image.data() + sizeof(Elf64_Ehdr) + sizeof(Elf64_Phdr),
              &second, sizeof(second));
  std::string error;
  assert(!Arm64ElfLoader::parse(image, error).has_value());
}

}  // namespace

int main() {
  test_parses_arm64_executable_load_plan();
  test_accepts_position_independent_executable();
  test_rejects_non_arm64_and_truncated_header();
  test_rejects_writable_executable_segment();
  test_rejects_segment_outside_file_and_entry_outside_executable();
  test_parses_and_rejects_interpreter_paths();
  test_rejects_overlapping_load_segments();
  return 0;
}
