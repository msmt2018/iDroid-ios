// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/crc32c.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <string_view>

int main() {
  constexpr std::string_view sample = "123456789";
  constexpr std::uint32_t initial = 0xFFFFFFFFU;

  const std::uint32_t whole =
      zerodroid::gsi::crc32c(initial, sample.data(), sample.size());
  assert(whole == 0x1CF96D7CU);

  const std::uint32_t first =
      zerodroid::gsi::crc32c(initial, sample.data(), 4);
  const std::uint32_t continued =
      zerodroid::gsi::crc32c(first, sample.data() + 4, sample.size() - 4);
  assert(continued == whole);

  const std::array<std::uint8_t, 4> empty_input{};
  const std::uint32_t unchanged =
      zerodroid::gsi::crc32c(initial, empty_input.data(), 0);
  assert(unchanged == initial);

  return 0;
}
