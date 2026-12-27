// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_importer.h"

#include <utility>

namespace zerodroid::gsi {
namespace {

class TransactionGuard final {
 public:
  explicit TransactionGuard(GsiImageWriteTransaction& transaction)
      : transaction_(transaction) {}

  TransactionGuard(const TransactionGuard&) = delete;
  TransactionGuard& operator=(const TransactionGuard&) = delete;

  ~TransactionGuard() {
    if (!committed_) {
      transaction_.rollback();
    }
  }

  [[nodiscard]] bool commit(std::string& error) {
    if (!transaction_.commit(error)) {
      return false;
    }
    committed_ = true;
    return true;
  }

 private:
  GsiImageWriteTransaction& transaction_;
  bool committed_ = false;
};

}  // namespace

GsiImportResult GsiImporter::import_zip(
    std::shared_ptr<const ZipRandomAccessSource> source,
    const ZipRawDeflateDecoder* deflate_decoder,
    GsiImportStorage& storage) const {
  ZipArchiveParseResult parsed = ZipArchive::open(std::move(source));
  if (!parsed.ok()) {
    return {.success = false,
            .error = parsed.error.has_value() ? parsed.error->message
                                              : "Unable to parse GSI ZIP"};
  }

  const ZipEntry* image = parsed.archive->find_system_image();
  if (image == nullptr) {
    return {.success = false, .error = "GSI ZIP has no system.img"};
  }
  if (image->uncompressed_size > maximum_image_bytes_) {
    return {.success = false,
            .error = "system.img exceeds configured import limit"};
  }

  std::string error;
  std::unique_ptr<GsiImageWriteTransaction> transaction =
      storage.begin_system_image(error);
  if (!transaction) {
    return {.success = false,
            .error = error.empty() ? "Unable to begin GSI import transaction"
                                   : std::move(error)};
  }

  TransactionGuard guard(*transaction);
  if (!parsed.archive->extract_system_image(
          *transaction, deflate_decoder, maximum_image_bytes_, error)) {
    return {.success = false,
            .error = error.empty() ? "GSI system.img extraction failed"
                                   : std::move(error)};
  }
  if (!guard.commit(error)) {
    return {.success = false,
            .error = error.empty() ? "Unable to commit GSI system.img"
                                   : std::move(error)};
  }

  return {.success = true,
          .error = {},
          .imported_bytes = image->uncompressed_size};
}

}  // namespace zerodroid::gsi
