// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace zerodroid::gsi {

class GuestImageSource {
 public:
  virtual ~GuestImageSource() = default;
  [[nodiscard]] virtual std::uint64_t size() const noexcept = 0;
  virtual bool read_at(std::uint64_t offset, void* destination,
                       std::size_t length, std::string& error) const = 0;
};

enum class GuestFilesystemType {
  kUnknown,
  kExt4,
  kErofs,
};

struct GuestFilesystemInfo {
  bool valid = false;
  GuestFilesystemType type = GuestFilesystemType::kUnknown;
  std::uint32_t block_size = 0;
  std::uint64_t block_count = 0;
  std::uint64_t filesystem_bytes = 0;
  std::string volume_name;
  std::string error;
};

struct GuestFilesystemProbeLimits {
  std::uint32_t minimum_block_size = 512;
  std::uint32_t maximum_block_size = 65536;
  std::uint64_t maximum_filesystem_bytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
};

class GuestFilesystemImageProbe final {
 public:
  explicit GuestFilesystemImageProbe(GuestFilesystemProbeLimits limits = {})
      : limits_(limits) {}

  [[nodiscard]] GuestFilesystemInfo inspect(
      const GuestImageSource& source) const;

 private:
  GuestFilesystemProbeLimits limits_;
};

}  // namespace zerodroid::gsi
