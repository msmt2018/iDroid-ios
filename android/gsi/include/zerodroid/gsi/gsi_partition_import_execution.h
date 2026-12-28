// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_import_plan.h"
#include "zerodroid/gsi/guest_filesystem_image_probe.h"
#include "zerodroid/gsi/zip_archive.h"
#include "zerodroid/gsi/sparse_image_stream.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace zerodroid::gsi {

struct GsiPartitionImportInput {
  std::string partition_name;
  const GuestImageSource* source = nullptr;
};

struct GsiPartitionSetTransactionDescriptor {
  std::string partition_name;
  std::uint64_t image_size_bytes = 0;
  FilesystemFormat filesystem_format = FilesystemFormat::kUnknown;
  std::string sha256;
};

// Implementations must stage every partition privately. commit_set() must
// atomically publish the complete set or publish none of it; a partial commit
// violates this interface contract. rollback_set() discards all staged data.
class GsiPartitionSetWriteTransaction {
 public:
  virtual ~GsiPartitionSetWriteTransaction() = default;
  [[nodiscard]] virtual bool write_partition(
      std::string_view partition_name,
      std::span<const std::uint8_t> bytes,
      std::string& error) = 0;
  [[nodiscard]] virtual bool commit_set(std::string& error) = 0;
  virtual void rollback_set() noexcept = 0;
};

class GsiPartitionSetImportStorage {
 public:
  virtual ~GsiPartitionSetImportStorage() = default;
  [[nodiscard]] virtual std::unique_ptr<GsiPartitionSetWriteTransaction>
  begin_partition_set(
      const std::vector<GsiPartitionSetTransactionDescriptor>& partitions,
      std::string& error) = 0;
};

enum class GsiPartitionImportPhase {
  kValidating,
  kPreparing,
  kImporting,
  kVerifying,
  kCommitting,
  kCompleted,
  kCancelled,
  kFailed,
};

struct GsiPartitionImportProgress {
  GsiPartitionImportPhase phase = GsiPartitionImportPhase::kValidating;
  std::string partition_name;
  std::uint64_t completed_bytes = 0;
  std::uint64_t partition_bytes = 0;
  std::uint64_t total_completed_bytes = 0;
  std::uint64_t total_bytes = 0;
  std::size_t completed_partitions = 0;
  std::size_t total_partitions = 0;
};

struct GsiPartitionImportOptions {
  std::size_t buffer_bytes = 64U * 1024U;
  std::uint64_t maximum_total_bytes = 32ULL * 1024ULL * 1024ULL * 1024ULL;
  std::atomic_bool* cancellation = nullptr;
  std::function<void(const GsiPartitionImportProgress&)> on_progress;
};

struct GsiPartitionImportResult {
  bool success = false;
  bool cancelled = false;
  GsiPartitionImportPhase final_phase = GsiPartitionImportPhase::kFailed;
  std::uint64_t imported_bytes = 0;
  std::size_t imported_partitions = 0;
  std::string error;
};

class GsiPartitionImportExecution final {
 public:
  [[nodiscard]] GsiPartitionImportResult execute(
      const std::shared_ptr<const GsiImportPlan>& plan,
      const std::vector<GsiPartitionImportInput>& inputs,
      GsiPartitionSetImportStorage& storage,
      const GsiPartitionImportOptions& options = {}) const;

  [[nodiscard]] GsiPartitionImportResult execute_zip(
      const std::shared_ptr<const GsiImportPlan>& plan,
      const ZipArchive& archive,
      const ZipRawDeflateDecoder* deflate_decoder,
      GsiPartitionSetImportStorage& storage,
      const GsiPartitionImportOptions& options = {}) const;

  [[nodiscard]] GsiPartitionImportResult execute_sparse(
      const std::shared_ptr<const GsiImportPlan>& plan,
      const std::vector<GsiPartitionImportInput>& inputs,
      GsiPartitionSetImportStorage& storage,
      const GsiPartitionImportOptions& options = {}) const;
};

}  // namespace zerodroid::gsi
