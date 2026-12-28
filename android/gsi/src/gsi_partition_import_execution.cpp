// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_import_execution.h"

#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <limits>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

namespace zerodroid::gsi {
namespace {

GsiPartitionImportResult failure(std::string error,
                                 GsiPartitionImportPhase phase,
                                 bool cancelled = false,
                                 std::uint64_t bytes = 0,
                                 std::size_t partitions = 0) {
  return {.success = false,
          .cancelled = cancelled,
          .final_phase = phase,
          .imported_bytes = bytes,
          .imported_partitions = partitions,
          .error = std::move(error)};
}

bool digest_matches(std::string_view expected, std::string_view actual) {
  if (expected.size() != actual.size()) return false;
  unsigned difference = 0;
  for (std::size_t index = 0; index < expected.size(); ++index) {
    difference |= static_cast<unsigned>(
        std::tolower(static_cast<unsigned char>(expected[index])) ^
        static_cast<unsigned char>(actual[index]));
  }
  return difference == 0;
}

class SetRollbackGuard final {
 public:
  explicit SetRollbackGuard(GsiPartitionSetWriteTransaction& transaction)
      : transaction_(transaction) {}
  SetRollbackGuard(const SetRollbackGuard&) = delete;
  SetRollbackGuard& operator=(const SetRollbackGuard&) = delete;
  ~SetRollbackGuard() {
    if (!committed_) transaction_.rollback_set();
  }
  bool commit(std::string& error) {
    if (!transaction_.commit_set(error)) return false;
    committed_ = true;
    return true;
  }

 private:
  GsiPartitionSetWriteTransaction& transaction_;
  bool committed_ = false;
};

bool is_cancelled(const GsiPartitionImportOptions& options) noexcept {
  return options.cancellation != nullptr &&
         options.cancellation->load(std::memory_order_relaxed);
}

void publish(const GsiPartitionImportOptions& options,
             GsiPartitionImportPhase phase,
             std::string_view partition,
             std::uint64_t completed,
             std::uint64_t partition_total,
             std::uint64_t total_completed,
             std::uint64_t total,
             std::size_t completed_partitions,
             std::size_t total_partitions) {
  if (!options.on_progress) return;
  options.on_progress({phase, std::string(partition), completed,
                       partition_total, total_completed, total,
                       completed_partitions, total_partitions});
}

}  // namespace

GsiPartitionImportResult GsiPartitionImportExecution::execute(
    const std::shared_ptr<const GsiImportPlan>& plan,
    const std::vector<GsiPartitionImportInput>& inputs,
    GsiPartitionSetImportStorage& storage,
    const GsiPartitionImportOptions& options) const {
  try {
    if (!plan) {
      return failure("A validated GSI import plan is required",
                     GsiPartitionImportPhase::kFailed);
    }
    if (plan->descriptor().container_format != ContainerFormat::kRawImage) {
      return failure("This execution path accepts raw partition images only; ZIP and sparse inputs require their container decoders",
                     GsiPartitionImportPhase::kFailed);
    }
    if (inputs.empty() ||
        inputs.size() != plan->partition_digests().size()) {
      return failure("Input partition count does not match the validated plan",
                     GsiPartitionImportPhase::kFailed);
    }
    if (options.buffer_bytes == 0 || options.buffer_bytes > 1024U * 1024U) {
      return failure("Partition import buffer size is outside supported bounds",
                     GsiPartitionImportPhase::kFailed);
    }

    std::map<std::string, const GuestImageSource*> source_by_name;
    for (const auto& input : inputs) {
      if (input.partition_name.empty() || input.source == nullptr ||
          !source_by_name.emplace(input.partition_name, input.source).second) {
        return failure("Partition inputs contain an empty, null, or duplicate entry",
                       GsiPartitionImportPhase::kFailed);
      }
    }

    std::vector<GsiPartitionSetTransactionDescriptor> descriptors;
    descriptors.reserve(plan->partition_digests().size());
    std::uint64_t total_bytes = 0;
    for (const auto& partition : plan->partition_digests()) {
      const auto found = source_by_name.find(partition.partition_name);
      if (found == source_by_name.end() || found->second->size() !=
                                               partition.image_size_bytes) {
        return failure(partition.partition_name +
                           ": source is missing or its size differs from the plan",
                       GsiPartitionImportPhase::kFailed);
      }
      if (partition.image_size_bytes >
          options.maximum_total_bytes -
              std::min(options.maximum_total_bytes, total_bytes)) {
        return failure("Partition set exceeds configured aggregate image limit",
                       GsiPartitionImportPhase::kFailed);
      }
      total_bytes += partition.image_size_bytes;
      descriptors.push_back({partition.partition_name,
                              partition.image_size_bytes,
                              partition.filesystem_format,
                              partition.sha256});
    }
    if (total_bytes == 0 || total_bytes > options.maximum_total_bytes) {
      return failure("Partition set has an invalid aggregate image size",
                     GsiPartitionImportPhase::kFailed);
    }
    if (is_cancelled(options)) {
      return failure("Partition import cancelled before transaction",
                     GsiPartitionImportPhase::kCancelled, true);
    }

    publish(options, GsiPartitionImportPhase::kValidating, {}, 0, total_bytes,
            0, total_bytes, 0, descriptors.size());

    std::string error;
    auto transaction = storage.begin_partition_set(descriptors, error);
    if (!transaction) {
      return failure(error.empty() ? "Unable to begin atomic partition-set transaction"
                                   : std::move(error),
                     GsiPartitionImportPhase::kFailed);
    }
    SetRollbackGuard rollback(*transaction);
    publish(options, GsiPartitionImportPhase::kPreparing, {}, 0, total_bytes,
            0, total_bytes, 0, descriptors.size());

    std::vector<std::uint8_t> buffer(options.buffer_bytes);
    std::uint64_t total_completed = 0;
    std::size_t completed_partitions = 0;
    for (const auto& partition : descriptors) {
      const GuestImageSource& source = *source_by_name.at(partition.partition_name);
      Sha256 digest;
      std::uint64_t completed = 0;
      publish(options, GsiPartitionImportPhase::kImporting,
              partition.partition_name, 0, partition.image_size_bytes,
              total_completed, total_bytes, completed_partitions,
              descriptors.size());

      while (completed < partition.image_size_bytes) {
        if (is_cancelled(options)) {
          return failure("Partition import cancelled",
                         GsiPartitionImportPhase::kCancelled, true,
                         total_completed, completed_partitions);
        }
        const std::size_t amount = static_cast<std::size_t>(
            std::min<std::uint64_t>(buffer.size(),
                                    partition.image_size_bytes - completed));
        if (!source.read_at(completed, buffer.data(), amount, error)) {
          return failure(partition.partition_name + ": " +
                             (error.empty() ? "source read failed" : error),
                         GsiPartitionImportPhase::kFailed, false,
                         total_completed, completed_partitions);
        }
        const std::span<const std::uint8_t> chunk(buffer.data(), amount);
        if (!transaction->write_partition(partition.partition_name, chunk,
                                          error)) {
          return failure(partition.partition_name + ": " +
                             (error.empty() ? "transaction rejected partition data"
                                            : error),
                         GsiPartitionImportPhase::kFailed, false,
                         total_completed, completed_partitions);
        }
        digest.update(chunk);
        completed += amount;
        total_completed += amount;
        publish(options, GsiPartitionImportPhase::kImporting,
                partition.partition_name, completed,
                partition.image_size_bytes, total_completed, total_bytes,
                completed_partitions, descriptors.size());
      }

      publish(options, GsiPartitionImportPhase::kVerifying,
              partition.partition_name, completed,
              partition.image_size_bytes, total_completed, total_bytes,
              completed_partitions, descriptors.size());
      if (!digest_matches(partition.sha256, digest.finish())) {
        return failure(partition.partition_name +
                           ": SHA-256 does not match the validated import plan",
                       GsiPartitionImportPhase::kFailed, false,
                       total_completed, completed_partitions);
      }
      ++completed_partitions;
    }

    if (is_cancelled(options)) {
      return failure("Partition import cancelled before atomic commit",
                     GsiPartitionImportPhase::kCancelled, true,
                     total_completed, completed_partitions);
    }
    publish(options, GsiPartitionImportPhase::kCommitting, {}, total_bytes,
            total_bytes, total_completed, total_bytes,
            completed_partitions, descriptors.size());
    if (!rollback.commit(error)) {
      return failure(error.empty() ? "Atomic partition-set commit failed"
                                   : std::move(error),
                     GsiPartitionImportPhase::kFailed, false,
                     total_completed, completed_partitions);
    }

    try {
      publish(options, GsiPartitionImportPhase::kCompleted, {}, total_bytes,
              total_bytes, total_completed, total_bytes,
              completed_partitions, descriptors.size());
    } catch (...) {
      // A committed transaction cannot be reverted by an observer callback.
    }
    return {.success = true,
            .cancelled = false,
            .final_phase = GsiPartitionImportPhase::kCompleted,
            .imported_bytes = total_completed,
            .imported_partitions = completed_partitions,
            .error = {}};
  } catch (const std::exception& exception) {
    return failure(exception.what(), GsiPartitionImportPhase::kFailed);
  } catch (...) {
    return failure("Unknown exception during atomic partition import",
                   GsiPartitionImportPhase::kFailed);
  }
}

}  // namespace zerodroid::gsi
