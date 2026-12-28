// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_import_plan.h"
#include "zerodroid/gsi/gsi_importer.h"
#include "zerodroid/gsi/sparse_image_stream.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace zerodroid::gsi {

enum class GsiSparseImportPhase {
  kValidating,
  kPreparing,
  kExpanding,
  kVerifying,
  kCommitting,
  kCompleted,
  kCancelled,
  kFailed,
};

struct GsiSparseImportProgress {
  GsiSparseImportPhase phase = GsiSparseImportPhase::kValidating;
  std::uint64_t completed_bytes = 0;
  std::uint64_t total_bytes = 0;
  std::uint32_t completed_chunks = 0;
  std::uint32_t total_chunks = 0;
};

struct GsiSparseImportOptions {
  std::uint64_t maximum_image_bytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
  std::size_t buffer_bytes = 64U * 1024U;
  std::atomic_bool* cancellation = nullptr;
  std::function<void(const GsiSparseImportProgress&)> on_progress;
};

struct GsiSparseImportResult {
  bool success = false;
  bool cancelled = false;
  GsiSparseImportPhase final_phase = GsiSparseImportPhase::kFailed;
  std::uint64_t imported_bytes = 0;
  std::uint32_t sparse_crc32 = 0;
  std::string sha256;
  std::string error;
};

class GsiSparseImportExecution final {
 public:
  [[nodiscard]] GsiSparseImportResult execute(
      const std::shared_ptr<const GsiImportPlan>& plan,
      const GuestImageSource& sparse_source,
      GsiImportStorage& storage,
      const GsiSparseImportOptions& options = {}) const;
};

}  // namespace zerodroid::gsi
