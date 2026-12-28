// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/guest_filesystem_image_probe.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace zerodroid::gsi {

class SparseImageStreamSink {
 public:
  virtual ~SparseImageStreamSink() = default;
  [[nodiscard]] virtual bool write(std::span<const std::uint8_t> bytes) = 0;
};

struct SparseImageStreamProgress {
  std::uint64_t completed_bytes = 0;
  std::uint64_t total_bytes = 0;
  std::uint32_t completed_chunks = 0;
  std::uint32_t total_chunks = 0;
};

struct SparseImageStreamOptions {
  std::uint64_t maximum_logical_bytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
  std::size_t buffer_bytes = 64U * 1024U;
  std::atomic_bool* cancellation = nullptr;
  std::function<void(const SparseImageStreamProgress&)> on_progress;
};

struct SparseImageStreamResult {
  bool success = false;
  bool cancelled = false;
  std::uint64_t expanded_bytes = 0;
  std::uint32_t crc32 = 0;
  std::string error;
};

class SparseImageStream final {
 public:
  [[nodiscard]] SparseImageStreamResult expand(
      const GuestImageSource& source, SparseImageStreamSink& sink,
      const SparseImageStreamOptions& options = {}) const;
};

}  // namespace zerodroid::gsi
