// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/zip_archive.h"

#include <memory>
#include <string>

namespace zerodroid::gsi {

class GsiImageWriteTransaction : public ZipOutputSink {
 public:
  ~GsiImageWriteTransaction() override = default;
  [[nodiscard]] virtual bool commit(std::string& error) = 0;
  virtual void rollback() noexcept = 0;
};

class GsiImportStorage {
 public:
  virtual ~GsiImportStorage() = default;
  [[nodiscard]] virtual std::unique_ptr<GsiImageWriteTransaction>
  begin_system_image(std::string& error) = 0;
};

struct GsiImportResult {
  bool success = false;
  std::string error;
  std::uint64_t imported_bytes = 0;
};

class GsiImporter final {
 public:
  explicit GsiImporter(std::uint64_t maximum_image_bytes)
      : maximum_image_bytes_(maximum_image_bytes) {}

  [[nodiscard]] GsiImportResult import_zip(
      std::shared_ptr<const ZipRandomAccessSource> source,
      const ZipRawDeflateDecoder* deflate_decoder,
      GsiImportStorage& storage) const;

 private:
  std::uint64_t maximum_image_bytes_;
};

}  // namespace zerodroid::gsi
