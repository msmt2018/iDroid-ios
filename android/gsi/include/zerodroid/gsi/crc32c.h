// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

namespace zerodroid::gsi {

// Computes the raw CRC32C state used by the Linux kernel crc32c() API.
// The caller supplies the initial state (normally 0xFFFFFFFF for ext4).
// No final XOR is applied; the returned value can be passed to a subsequent
// call to continue a checksum over another byte range.
[[nodiscard]] std::uint32_t crc32c(std::uint32_t seed,
                                   const void* data,
                                   std::size_t length) noexcept;

}  // namespace zerodroid::gsi
