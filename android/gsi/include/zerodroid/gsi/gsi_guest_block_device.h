// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace zerodroid::gsi {

class GsiGuestBlockDevice final {
 public:
  static constexpr std::uint32_t kLogicalBlockSize = 512;

  explicit GsiGuestBlockDevice(const GuestImageSource& image) noexcept;

  [[nodiscard]] std::uint64_t block_count() const noexcept;
  [[nodiscard]] std::uint64_t image_size_bytes() const noexcept;

  [[nodiscard]] bool read_blocks(std::uint64_t first_block,
                                 std::uint32_t block_count,
                                 void* destination,
                                 std::size_t destination_capacity,
                                 std::string& error) const;

  [[nodiscard]] bool write_blocks(std::uint64_t first_block,
                                  std::uint32_t block_count,
                                  const void* source,
                                  std::size_t source_size,
                                  std::string& error) const noexcept;

 private:
  const GuestImageSource& image_;
};

}  // namespace zerodroid::gsi
