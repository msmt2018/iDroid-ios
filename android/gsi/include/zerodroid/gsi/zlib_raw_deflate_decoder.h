// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "zerodroid/gsi/zip_archive.h"

namespace zerodroid::gsi {

class ZlibRawDeflateDecoder final : public ZipRawDeflateDecoder {
 public:
  [[nodiscard]] bool decode(
      const ZipRandomAccessSource& source, std::uint64_t compressed_offset,
      std::uint64_t compressed_size, std::uint64_t expected_size,
      ZipOutputSink& output, std::string& error) const override;
};

}  // namespace zerodroid::gsi
