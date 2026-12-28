// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_import_execution.h"
#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <exception>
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

class ProgressSink final : public ZipOutputSink {
 public:
  ProgressSink(GsiImageWriteTransaction& transaction,
               const GsiImportExecutionOptions& options,
               std::uint64_t total)
      : transaction_(transaction), options_(options), total_(total) {}

  bool write(std::span<const std::uint8_t> bytes) override {
    if (is_cancelled()) {
      cancelled_ = true;
      error_ = "GSI import cancelled";
      return false;
    }
    if (bytes.size() > total_ - std::min(total_, completed_)) {
      error_ = "ZIP extractor emitted more bytes than declared";
      return false;
    }
    if (!transaction_.write(bytes)) {
      error_ = "GSI image transaction rejected output bytes";
      return false;
    }
    completed_ += bytes.size();
    digest_.update(bytes);
    publish(GsiImportExecutionPhase::kExtracting);
    return true;
  }

  [[nodiscard]] bool cancelled() const noexcept { return cancelled_; }
  [[nodiscard]] bool is_cancelled() const noexcept {
    return options_.cancellation != nullptr &&
           options_.cancellation->load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint64_t completed() const noexcept { return completed_; }
  [[nodiscard]] const std::string& error() const noexcept { return error_; }
  [[nodiscard]] std::string digest() noexcept { return digest_.finish(); }

  void publish(GsiImportExecutionPhase phase) const {
    if (options_.on_progress) {
      options_.on_progress({phase, completed_, total_});
    }
  }

 private:
  GsiImageWriteTransaction& transaction_;
  const GsiImportExecutionOptions& options_;
  std::uint64_t total_ = 0;
  std::uint64_t completed_ = 0;
  bool cancelled_ = false;
  std::string error_;
  Sha256 digest_;
};

GsiImportExecutionResult failure(std::string error,
                                 GsiImportExecutionPhase phase,
                                 bool cancelled = false,
                                 std::uint64_t bytes = 0) {
  return {.success = false,
          .cancelled = cancelled,
          .final_phase = phase,
          .imported_bytes = bytes,
          .error = std::move(error)};
}

}  // namespace

GsiImportExecutionResult GsiImportExecution::execute(
    const std::shared_ptr<const GsiImportPlan>& plan,
    std::shared_ptr<const ZipRandomAccessSource> source,
    GsiImportStorage& storage,
    const GsiImportExecutionOptions& options) const try {
  if (!plan) {
    return failure("A validated GSI import plan is required",
                   GsiImportExecutionPhase::kFailed);
  }
  if (!source) {
    return failure("A ZIP source is required",
                   GsiImportExecutionPhase::kFailed);
  }
  if (plan->descriptor().container_format != ContainerFormat::kZipArchive) {
    return failure("Import plan container format is not ZIP",
                   GsiImportExecutionPhase::kFailed);
  }
  if (options.maximum_image_bytes == 0 ||
      options.maximum_image_bytes > ZipArchive::kMaxSystemImageBytes) {
    return failure("Configured image limit is outside supported bounds",
                   GsiImportExecutionPhase::kFailed);
  }
  if (options.cancellation != nullptr &&
      options.cancellation->load(std::memory_order_relaxed)) {
    return failure("GSI import cancelled before execution",
                   GsiImportExecutionPhase::kCancelled, true);
  }

  ZipArchiveParseResult parsed = ZipArchive::open(std::move(source));
  if (!parsed.ok()) {
    return failure(parsed.error ? parsed.error->message
                                : "Unable to parse GSI ZIP",
                   GsiImportExecutionPhase::kFailed);
  }
  const ZipEntry* image = parsed.archive->find_system_image();
  if (image == nullptr) {
    return failure("GSI ZIP has no system.img",
                   GsiImportExecutionPhase::kFailed);
  }
  if (image->uncompressed_size > options.maximum_image_bytes) {
    return failure("system.img exceeds configured import limit",
                   GsiImportExecutionPhase::kFailed);
  }
  if (plan->descriptor().image_size_bytes != image->uncompressed_size) {
    return failure("Import plan system image size does not match ZIP entry",
                   GsiImportExecutionPhase::kFailed);
  }

  std::string error;
  auto transaction = storage.begin_system_image(error);
  if (!transaction) {
    return failure(error.empty() ? "Unable to begin GSI import transaction"
                                 : std::move(error),
                   GsiImportExecutionPhase::kFailed);
  }
  RollbackGuard rollback(*transaction);
  ProgressSink sink(*transaction, options, image->uncompressed_size);
  sink.publish(GsiImportExecutionPhase::kPreparing);

  if (sink.is_cancelled()) {
    return failure("GSI import cancelled before extraction",
                   GsiImportExecutionPhase::kCancelled, true);
  }
  sink.publish(GsiImportExecutionPhase::kExtracting);
  if (!parsed.archive->extract_system_image(
          sink, options.deflate_decoder, options.maximum_image_bytes, error)) {
    const bool cancelled = sink.cancelled() || sink.is_cancelled();
    const std::string message =
        !sink.error().empty()
            ? sink.error()
            : (error.empty() ? "GSI system.img extraction failed" : error);
    return failure(message,
                   cancelled ? GsiImportExecutionPhase::kCancelled
                             : GsiImportExecutionPhase::kFailed,
                   cancelled, sink.completed());
  }
  if (sink.completed() != image->uncompressed_size) {
    return failure("Extracted byte count differs from ZIP metadata",
                   GsiImportExecutionPhase::kFailed, false, sink.completed());
  }
  if (!digest_matches(plan->descriptor().sha256, sink.digest())) {
    return failure("Extracted system.img SHA-256 does not match the validated import plan",
                   GsiImportExecutionPhase::kFailed, false, sink.completed());
  }
  if (sink.is_cancelled()) {
    return failure("GSI import cancelled before commit",
                   GsiImportExecutionPhase::kCancelled, true, sink.completed());
  }

  sink.publish(GsiImportExecutionPhase::kCommitting);
  if (!rollback.commit(error)) {
    return failure(error.empty() ? "Unable to commit GSI system.img"
                                 : std::move(error),
                   GsiImportExecutionPhase::kFailed, false, sink.completed());
  }
  try {
    sink.publish(GsiImportExecutionPhase::kCompleted);
  } catch (...) {
    // Completion is already committed; observer failures cannot undo it.
  }
  return {.success = true,
          .cancelled = false,
          .final_phase = GsiImportExecutionPhase::kCompleted,
          .imported_bytes = sink.completed(),
          .error = {}}; } catch (const std::exception& exception) {
  return failure(exception.what(), GsiImportExecutionPhase::kFailed);
} catch (...) {
  return failure("Unknown exception from GSI import callback or execution", GsiImportExecutionPhase::kFailed);
}

}  // namespace zerodroid::gsi
