// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_import_execution.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdint>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

class Sha256 final {
 public:
  void update(std::span<const std::uint8_t> input) noexcept {
    total_bytes_ += input.size();
    for (const std::uint8_t byte : input) {
      block_[block_size_++] = byte;
      if (block_size_ == block_.size()) {
        transform();
        block_size_ = 0;
      }
    }
  }

  std::string finish() noexcept {
    const std::uint64_t bit_length = total_bytes_ * 8U;
    block_[block_size_++] = 0x80U;
    if (block_size_ > 56) {
      while (block_size_ < block_.size()) block_[block_size_++] = 0;
      transform();
      block_size_ = 0;
    }
    while (block_size_ < 56) block_[block_size_++] = 0;
    for (int shift = 56; shift >= 0; shift -= 8) {
      block_[block_size_++] =
          static_cast<std::uint8_t>(bit_length >> shift);
    }
    transform();

    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const std::uint32_t word : state_) {
      for (int shift = 28; shift >= 0; shift -= 4) {
        result.push_back(hex[(word >> shift) & 0x0fU]);
      }
    }
    return result;
  }

 private:
  static constexpr std::array<std::uint32_t, 64> kRoundConstants{{
      0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
      0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
      0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
      0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
      0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
      0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
      0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
      0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
      0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
      0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
      0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
      0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
      0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
      0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
      0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
      0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U}};
  static constexpr std::uint32_t choose(std::uint32_t x, std::uint32_t y,
                                        std::uint32_t z) noexcept {
    return (x & y) ^ (~x & z);
  }
  static constexpr std::uint32_t majority(std::uint32_t x, std::uint32_t y,
                                          std::uint32_t z) noexcept {
    return (x & y) ^ (x & z) ^ (y & z);
  }
  void transform() noexcept {
    std::array<std::uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) {
      const std::size_t offset = i * 4;
      words[i] = (static_cast<std::uint32_t>(block_[offset]) << 24U) |
                 (static_cast<std::uint32_t>(block_[offset + 1]) << 16U) |
                 (static_cast<std::uint32_t>(block_[offset + 2]) << 8U) |
                 static_cast<std::uint32_t>(block_[offset + 3]);
    }
    for (std::size_t i = 16; i < words.size(); ++i) {
      const auto s0 = std::rotr(words[i - 15], 7) ^
                      std::rotr(words[i - 15], 18) ^ (words[i - 15] >> 3U);
      const auto s1 = std::rotr(words[i - 2], 17) ^
                      std::rotr(words[i - 2], 19) ^ (words[i - 2] >> 10U);
      words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }

    auto a = state_[0];
    auto b = state_[1];
    auto c = state_[2];
    auto d = state_[3];
    auto e = state_[4];
    auto f = state_[5];
    auto g = state_[6];
    auto h = state_[7];
    for (std::size_t i = 0; i < words.size(); ++i) {
      const auto sum1 =
          std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
      const auto temp1 =
          h + sum1 + choose(e, f, g) + kRoundConstants[i] + words[i];
      const auto sum0 =
          std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
      const auto temp2 = sum0 + majority(a, b, c);
      h = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }

  std::array<std::uint32_t, 8> state_{{
      0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
      0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U}};
  std::array<std::uint8_t, 64> block_{};
  std::size_t block_size_ = 0;
  std::uint64_t total_bytes_ = 0;
};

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
    const GsiImportExecutionOptions& options) const {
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
  sink.publish(GsiImportExecutionPhase::kCompleted);
  return {.success = true,
          .cancelled = false,
          .final_phase = GsiImportExecutionPhase::kCompleted,
          .imported_bytes = sink.completed(),
          .error = {}};
}

}  // namespace zerodroid::gsi
