// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace zerodroid::guest::arm64 {

class Arm64ElfImage final {
 public:
  [[nodiscard]] static std::optional<Arm64ElfImage> copy_of(
      std::span<const std::byte> bytes, std::string& error,
      std::uint64_t maximum_size = 4ULL * 1024ULL * 1024ULL * 1024ULL);

  [[nodiscard]] std::uint64_t size() const noexcept;
  [[nodiscard]] bool read_exact(std::uint64_t offset,
                                std::span<std::byte> destination,
                                std::string& error) const;
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept;
  [[nodiscard]] bool empty() const noexcept;

 private:
  explicit Arm64ElfImage(
      std::shared_ptr<const std::vector<std::byte>> storage) noexcept;

  std::shared_ptr<const std::vector<std::byte>> storage_;
};

}  // namespace zerodroid::guest::arm64
