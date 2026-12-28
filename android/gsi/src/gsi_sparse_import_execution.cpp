// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_sparse_import_execution.h"

#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <span>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

bool digest_matches(std::string_view expected, std::string_view actual) {
  if (expected.size() != actual.size()) return false;
  unsigned difference = 0;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    difference |= static_cast<unsigned>(
        std::tolower(static_cast<unsigned char>(expected[i])) ^
        static_cast<unsigned char>(actual[i]));
  }
  return difference == 0;
}

GsiSparseImportResult failure(std::string error, GsiSparseImportPhase phase,
                              bool cancelled = false,
                              std::uint64_t bytes = 0,
                              std::uint32_t crc = 0,
                              std::string digest = {}) {
  return {.success = false,
          .cancelled = cancelled,
          .final_phase = phase,
          .imported_bytes = bytes,
          .sparse_crc32 = crc,
          .sha256 = std::move(digest),
          .error = std::move(error)};
}

class RollbackGuard final {
 public:
  explicit RollbackGuard(GsiImageWriteTransaction& transaction)
      : transaction_(transaction) {}
  RollbackGuard(const RollbackGuard&) = delete;
  RollbackGuard& operator=(const RollbackGuard&) = delete;
  ~RollbackGuard() {
    if (!committed_) transaction_.rollback();
  }
  bool commit(std::string& error) {
    if (!transaction_.commit(error)) return false;
    committed_ = true;
    return true;
  }
 private:
  GsiImageWriteTransaction& transaction_;
  bool committed_ = false;
};

class DigestingSink final : public SparseImageStreamSink {
 public:
  explicit DigestingSink(GsiImageWriteTransaction& transaction)
      : transaction_(transaction) {}
  bool write(std::span<const std::uint8_t> bytes) override {
    if (!transaction_.write(bytes)) {
      error_ = "GSI image transaction rejected expanded sparse bytes";
      return false;
    }
    digest_.update(bytes);
    return true;
  }
  std::string finish_digest() noexcept { return digest_.finish(); }
  const std::string& error() const noexcept { return error_; }
 private:
  GsiImageWriteTransaction& transaction_;
  Sha256 digest_;
  std::string error_;
};

}  // namespace

GsiSparseImportResult GsiSparseImportExecution::execute(
    const std::shared_ptr<const GsiImportPlan>& plan,
    const GuestImageSource& sparse_source,
    GsiImportStorage& storage,
    const GsiSparseImportOptions& options) const try {
  if (!plan) {
    return failure("A validated GSI import plan is required",
                   GsiSparseImportPhase::kFailed);
  }
  if (plan->descriptor().container_format !=
      ContainerFormat::kAndroidSparseImage) {
    return failure("Import plan container format is not Android Sparse",
                   GsiSparseImportPhase::kFailed);
  }
  if (options.maximum_image_bytes == 0 ||
      options.buffer_bytes == 0 ||
      options.buffer_bytes > 1024U * 1024U) {
    return failure("Sparse import limits are outside supported bounds",
                   GsiSparseImportPhase::kFailed);
  }
  if (plan->descriptor().image_size_bytes == 0 ||
      plan->descriptor().image_size_bytes > options.maximum_image_bytes) {
    return failure("Validated expanded system image size exceeds import limit",
                   GsiSparseImportPhase::kFailed);
  }
  if (options.cancellation != nullptr &&
      options.cancellation->load(std::memory_order_relaxed)) {
    return failure("Sparse import cancelled before execution",
                   GsiSparseImportPhase::kCancelled, true);
  }
  if (options.on_progress) {
    options.on_progress({GsiSparseImportPhase::kValidating, 0,
                         plan->descriptor().image_size_bytes, 0, 0});
  }

  std::string error;
  auto transaction = storage.begin_system_image(error);
  if (!transaction) {
    return failure(error.empty() ? "Unable to begin sparse GSI transaction"
                                 : std::move(error),
                   GsiSparseImportPhase::kFailed);
  }
  RollbackGuard rollback(*transaction);
  DigestingSink digest_sink(*transaction);
  SparseImageStreamOptions stream_options;
  stream_options.maximum_logical_bytes = options.maximum_image_bytes;
  stream_options.buffer_bytes = options.buffer_bytes;
  stream_options.cancellation = options.cancellation;
  stream_options.on_progress = [&options](const SparseImageStreamProgress& p) {
    if (options.on_progress) {
      options.on_progress({GsiSparseImportPhase::kExpanding,
                           p.completed_bytes, p.total_bytes,
                           p.completed_chunks, p.total_chunks});
    }
  };

  if (options.on_progress) {
    options.on_progress({GsiSparseImportPhase::kPreparing, 0,
                         plan->descriptor().image_size_bytes, 0, 0});
  }
  const SparseImageStreamResult expanded =
      SparseImageStream{}.expand(sparse_source, digest_sink, stream_options);
  if (!expanded.success) {
    const bool cancelled = expanded.cancelled ||
        (options.cancellation != nullptr &&
         options.cancellation->load(std::memory_order_relaxed));
    const std::string message = !digest_sink.error().empty()
                                    ? digest_sink.error()
                                    : expanded.error;
    return failure(message.empty() ? "Sparse image expansion failed" : message,
                   cancelled ? GsiSparseImportPhase::kCancelled
                             : GsiSparseImportPhase::kFailed,
                   cancelled, expanded.expanded_bytes, expanded.crc32);
  }
  if (expanded.expanded_bytes != plan->descriptor().image_size_bytes) {
    return failure("Expanded sparse image size differs from validated plan",
                   GsiSparseImportPhase::kFailed, false,
                   expanded.expanded_bytes, expanded.crc32);
  }
  if (options.on_progress) {
    options.on_progress({GsiSparseImportPhase::kVerifying,
                         expanded.expanded_bytes,
                         plan->descriptor().image_size_bytes,
                         0, 0});
  }
  const std::string digest = digest_sink.finish_digest();
  if (!digest_matches(plan->descriptor().sha256, digest)) {
    return failure("Expanded system.img SHA-256 does not match validated import plan",
                   GsiSparseImportPhase::kFailed, false,
                   expanded.expanded_bytes, expanded.crc32, digest);
  }
  if (options.cancellation != nullptr &&
      options.cancellation->load(std::memory_order_relaxed)) {
    return failure("Sparse import cancelled before commit",
                   GsiSparseImportPhase::kCancelled, true,
                   expanded.expanded_bytes, expanded.crc32, digest);
  }
  if (options.on_progress) {
    options.on_progress({GsiSparseImportPhase::kCommitting,
                         expanded.expanded_bytes,
                         plan->descriptor().image_size_bytes, 0, 0});
  }
  if (!rollback.commit(error)) {
    return failure(error.empty() ? "Unable to commit sparse system image"
                                 : std::move(error),
                   GsiSparseImportPhase::kFailed, false,
                   expanded.expanded_bytes, expanded.crc32, digest);
  }
  if (options.on_progress) {
    try {
      options.on_progress({GsiSparseImportPhase::kCompleted,
                           expanded.expanded_bytes,
                           plan->descriptor().image_size_bytes, 0, 0});
    } catch (...) {
      // Completion is already committed; observer failures cannot undo it.
    }
  }
  return {.success = true,
          .cancelled = false,
          .final_phase = GsiSparseImportPhase::kCompleted,
          .imported_bytes = expanded.expanded_bytes,
          .sparse_crc32 = expanded.crc32,
          .sha256 = digest,
          .error = {}}; } catch (const std::exception& exception) {
  return failure(exception.what(), GsiSparseImportPhase::kFailed);
} catch (...) {
  return failure("Unknown exception from GSI import callback or execution", GsiSparseImportPhase::kFailed);
}

}  // namespace zerodroid::gsi
