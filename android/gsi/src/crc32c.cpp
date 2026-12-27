// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/crc32c.h"

#include <cstdint>

namespace zerodroid::gsi {

std::uint32_t crc32c(std::uint32_t seed, const void* data,
                     std::size_t length) noexcept {
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  std::uint32_t crc = seed;
  for (std::size_t index = 0; index < length; ++index) {
    crc ^= bytes[index];
    for (unsigned bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask =
          static_cast<std::uint32_t>(0U - (crc & 1U));
      crc = (crc >> 1U) ^ (0x82F63B78U & mask);
    }
  }
  return crc;
}

}  // namespace zerodroid::gsi
