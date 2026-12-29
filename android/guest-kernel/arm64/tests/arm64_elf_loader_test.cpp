// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/guest/arm64/arm64_elf_loader.h"

#include <cassert>
#include <cstring>
#include <elf.h>
#include <limits>
#include <string>
#include <vector>

namespace {
using zerodroid::guest::arm64::Arm64ElfImageType;
using zerodroid::guest::arm64::Arm64ElfLimits;
using zerodroid::guest::arm64::Arm64ElfLoader;
constexpr std::size_t kPhoff = sizeof(Elf64_Ehdr);
constexpr std::size_t kData = 0x1000;

std::vector<std::byte> make_elf(std::uint16_t type = ET_EXEC) {
  std::vector<std::byte> image(kData + 16);
  Elf64_Ehdr h{};
  std::memcpy(h.e_ident, ELFMAG, SELFMAG);
  h.e_ident[EI_CLASS] = ELFCLASS64;
  h.e_ident[EI_DATA] = ELFDATA2LSB;
  h.e_ident[EI_VERSION] = EV_CURRENT;
  h.e_type = type;
  h.e_machine = EM_AARCH64;
  h.e_version = EV_CURRENT;
  h.e_entry = 0x400000;
  h.e_phoff = kPhoff;
  h.e_ehsize = sizeof(h);
  h.e_phentsize = sizeof(Elf64_Phdr);
  h.e_phnum = 1;
  std::memcpy(image.data(), &h, sizeof(h));
  Elf64_Phdr p{};
  p.p_type = PT_LOAD;
  p.p_flags = PF_R | PF_X;
  p.p_offset = kData;
  p.p_vaddr = 0x400000;
  p.p_filesz = 16;
  p.p_memsz = 32;
  p.p_align = 0x1000;
  std::memcpy(image.data() + kPhoff, &p, sizeof(p));
  return image;
}

std::vector<std::byte> make_explicit_phdr_elf() {
  constexpr std::uint64_t kBase = 0x400000;
  std::vector<std::byte> image(kData);
  Elf64_Ehdr h{};
  std::memcpy(h.e_ident, ELFMAG, SELFMAG);
  h.e_ident[EI_CLASS] = ELFCLASS64;
  h.e_ident[EI_DATA] = ELFDATA2LSB;
  h.e_ident[EI_VERSION] = EV_CURRENT;
  h.e_type = ET_EXEC;
  h.e_machine = EM_AARCH64;
  h.e_version = EV_CURRENT;
  h.e_entry = kBase + 0x100;
  h.e_phoff = kPhoff;
  h.e_ehsize = sizeof(h);
  h.e_phentsize = sizeof(Elf64_Phdr);
  h.e_phnum = 2;
  std::memcpy(image.data(), &h, sizeof(h));

  Elf64_Phdr load{};
  load.p_type = PT_LOAD;
  load.p_flags = PF_R | PF_X;
  load.p_offset = 0;
  load.p_vaddr = kBase;
  load.p_filesz = image.size();
  load.p_memsz = image.size();
  load.p_align = kData;
  std::memcpy(image.data() + kPhoff, &load, sizeof(load));

  Elf64_Phdr phdr{};
  phdr.p_type = PT_PHDR;
  phdr.p_offset = kPhoff;
  phdr.p_vaddr = kBase + kPhoff;
  phdr.p_filesz = 2 * sizeof(Elf64_Phdr);
  phdr.p_memsz = 2 * sizeof(Elf64_Phdr);
  std::memcpy(image.data() + kPhoff + sizeof(load), &phdr, sizeof(phdr));
  return image;
}

Elf64_Ehdr header_of(const std::vector<std::byte>& image) {
  Elf64_Ehdr h{};
  std::memcpy(&h, image.data(), sizeof(h));
  return h;
}
Elf64_Phdr program_of(const std::vector<std::byte>& image, std::size_t index = 0) {
  Elf64_Phdr p{};
  std::memcpy(&p, image.data() + kPhoff + index * sizeof(p), sizeof(p));
  return p;
}
void put_header(std::vector<std::byte>& image, const Elf64_Ehdr& h) {
  std::memcpy(image.data(), &h, sizeof(h));
}
void put_program(std::vector<std::byte>& image, const Elf64_Phdr& p,
                 std::size_t index = 0) {
  std::memcpy(image.data() + kPhoff + index * sizeof(p), &p, sizeof(p));
}

void test_basic_exec_and_unmapped_phdr() {
  auto image = make_elf();
  std::string error;
  const auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan && error.empty());
  assert(plan->image_type == Arm64ElfImageType::kExecutable);
  assert(plan->entry_point == 0x400000);
  assert(plan->load_segments.size() == 1);
  assert(plan->total_memory_size == 32);
  assert(!plan->has_program_header_address);
}

void test_phdr_address_is_derived_from_load_segment() {
  auto image = make_elf();
  image.resize(kData + sizeof(Elf64_Phdr));

  auto header = header_of(image);
  header.e_phoff = kData;
  put_header(image, header);

  auto load = program_of(image);
  load.p_filesz = sizeof(Elf64_Phdr);
  load.p_memsz = sizeof(Elf64_Phdr) + 16;
  put_program(image, load);
  std::memcpy(image.data() + kData, image.data() + kPhoff, sizeof(Elf64_Phdr));

  std::string error;
  const auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan && error.empty());
  assert(plan->has_program_header_address);
  assert(plan->program_header_address == 0x400000);
}

void test_explicit_phdr_mapping_validation() {
  auto image = make_explicit_phdr_elf();
  std::string error;
  auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan && error.empty());
  assert(plan->has_program_header_address);
  assert(plan->program_header_address == 0x400000 + kPhoff);

  auto malformed = make_explicit_phdr_elf();
  auto phdr = program_of(malformed, 1);
  phdr.p_vaddr += 8;
  put_program(malformed, phdr, 1);
  assert(!Arm64ElfLoader::parse(malformed, error));

  malformed = make_explicit_phdr_elf();
  phdr = program_of(malformed, 1);
  phdr.p_offset += 1;
  put_program(malformed, phdr, 1);
  assert(!Arm64ElfLoader::parse(malformed, error));

  malformed = make_explicit_phdr_elf();
  auto load = program_of(malformed);
  load.p_filesz = sizeof(Elf64_Ehdr);
  put_program(malformed, load);
  assert(!Arm64ElfLoader::parse(malformed, error));
}

void test_pie_and_rejections() {
  auto image = make_elf(ET_DYN);
  std::string error;
  auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan && plan->image_type == Arm64ElfImageType::kPositionIndependent);

  auto h = header_of(image);
  h.e_machine = EM_X86_64;
  put_header(image, h);
  assert(!Arm64ElfLoader::parse(image, error));

  image = make_elf();
  auto p = program_of(image);
  p.p_flags |= PF_W;
  put_program(image, p);
  assert(!Arm64ElfLoader::parse(image, error));

  image = make_elf();
  p = program_of(image);
  p.p_align = 3;
  put_program(image, p);
  assert(!Arm64ElfLoader::parse(image, error));

  image = make_elf();
  p = program_of(image);
  p.p_vaddr = std::numeric_limits<std::uint64_t>::max() - 8;
  p.p_memsz = 32;
  put_program(image, p);
  assert(!Arm64ElfLoader::parse(image, error));
}

void test_memory_limits_and_overlap() {
  auto image = make_elf();
  std::string error;
  Arm64ElfLimits limits;
  limits.maximum_total_memory = 16;
  assert(!Arm64ElfLoader::parse(image, error, limits));

  limits = {};
  limits.maximum_virtual_span = 16;
  assert(!Arm64ElfLoader::parse(image, error, limits));

  image = make_elf();
  image.resize(0x2010);
  auto h = header_of(image);
  h.e_phnum = 2;
  put_header(image, h);
  auto second = program_of(image);
  second.p_offset = 0x2000;
  second.p_vaddr = 0x400010;
  second.p_align = 1;
  put_program(image, second, 1);
  assert(!Arm64ElfLoader::parse(image, error));
}

void test_interpreter_path_validation() {
  auto image = make_elf();
  const std::string path = "/system/bin/linker64";
  const auto offset = image.size();
  image.resize(offset + path.size() + 1);
  std::memcpy(image.data() + offset, path.c_str(), path.size() + 1);
  auto h = header_of(image);
  h.e_phnum = 2;
  put_header(image, h);
  Elf64_Phdr interp{};
  interp.p_type = PT_INTERP;
  interp.p_offset = offset;
  interp.p_filesz = path.size() + 1;
  put_program(image, interp, 1);
  std::string error;
  const auto plan = Arm64ElfLoader::parse(image, error);
  assert(plan && plan->interpreter && *plan->interpreter == path);
  image[offset] = static_cast<std::byte>('x');
  assert(!Arm64ElfLoader::parse(image, error));
}

void test_invalid_headers_and_limits() {
  auto image = make_elf();
  std::string error = "stale";
  Arm64ElfLimits limits;
  limits.maximum_program_headers = 0;
  assert(!Arm64ElfLoader::parse(image, error, limits));
  assert(!error.empty());
  limits = {};
  assert(Arm64ElfLoader::parse(image, error));
  assert(error.empty());
  assert(!Arm64ElfLoader::parse(
      std::span<const std::byte>(image.data(), 8), error));
}
}  // namespace

int main() {
  test_basic_exec_and_unmapped_phdr();
  test_phdr_address_is_derived_from_load_segment();
  test_explicit_phdr_mapping_validation();
  test_pie_and_rejections();
  test_memory_limits_and_overlap();
  test_interpreter_path_validation();
  test_invalid_headers_and_limits();
  return 0;
}
