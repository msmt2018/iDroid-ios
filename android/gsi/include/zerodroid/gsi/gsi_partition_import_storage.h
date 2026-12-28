// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/gsi_partition_import_execution.h"
#include "zerodroid/gsi/gsi_guest_partition_store.h"

#include <memory>
#include <string>
#include <string_view>

namespace zerodroid::gsi {

// POSIX-backed generation store. The root directory must be inside the
// application's private container and must not be writable by untrusted peers.
// A complete partition generation is made visible by one atomic CURRENT rename.
class PosixGsiPartitionSetStorage final : public GsiPartitionSetImportStorage,
                                        public GsiGuestPartitionStore {
 public:
  explicit PosixGsiPartitionSetStorage(std::string root_directory);

  [[nodiscard]] std::unique_ptr<GsiPartitionSetWriteTransaction>
  begin_partition_set(
      const std::vector<GsiPartitionSetTransactionDescriptor>& partitions,
      std::string& error) override;

  [[nodiscard]] std::unique_ptr<GuestImageSource> open_current_partition(
      std::string_view partition_name, std::string& error) const;

  [[nodiscard]] std::unique_ptr<GsiGuestPartitionSetSnapshot>
  open_current_set(std::string& error) const override;

 private:
  std::string root_directory_;
};

}  // namespace zerodroid::gsi
