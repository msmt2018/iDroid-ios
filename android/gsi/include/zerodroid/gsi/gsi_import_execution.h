// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_import_plan.h"
#include "zerodroid/gsi/gsi_importer.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace zerodroid::gsi {

enum class GsiImportExecutionPhase {
  kIdle,
  kValidating,
  kPreparing,
  kExtracting,
  kCommitting,
  kCompleted,
  kCancelled,
  kFailed,
};

struct GsiImportProgress {
  GsiImportExecutionPhase phase = GsiImportExecutionPhase::kIdle;
  std::uint64_t completed_bytes = 0;
  std::uint64_t total_bytes = 0;
};

struct GsiImportExecutionOptions {
  std::uint64_t maximum_image_bytes = ZipArchive::kMaxSystemImageBytes;
  const ZipRawDeflateDecoder* deflate_decoder = nullptr;
  std::atomic_bool* cancellation = nullptr;
  std::function<void(const GsiImportProgress&)> on_progress;
};

struct GsiImportExecutionResult {
  bool success = false;
  bool cancelled = false;
  GsiImportExecutionPhase final_phase = GsiImportExecutionPhase::kFailed;
  std::uint64_t imported_bytes = 0;
  std::string error;
};

class GsiImportExecution final {
 public:
  [[nodiscard]] GsiImportExecutionResult execute(
      const std::shared_ptr<const GsiImportPlan>& plan,
      std::shared_ptr<const ZipRandomAccessSource> source,
      GsiImportStorage& storage,
      const GsiImportExecutionOptions& options = {}) const;
};

}  // namespace zerodroid::gsi
