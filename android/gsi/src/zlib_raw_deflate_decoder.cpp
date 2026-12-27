// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/zlib_raw_deflate_decoder.h"

#include <algorithm>
#include <array>
#include <limits>
#include <zlib.h>

namespace zerodroid::gsi {
namespace {

constexpr std::size_t kChunkSize = 64U * 1024U;

class InflateStream final {
 public:
  InflateStream() = default;
  InflateStream(const InflateStream&) = delete;
  InflateStream& operator=(const InflateStream&) = delete;

  ~InflateStream() {
    if (initialized_) {
      inflateEnd(&stream_);
    }
  }

  [[nodiscard]] bool initialize() {
    const int result = inflateInit2(&stream_, -MAX_WBITS);
    initialized_ = result == Z_OK;
    return initialized_;
  }

  [[nodiscard]] z_stream& stream() noexcept { return stream_; }

 private:
  z_stream stream_{};
  bool initialized_ = false;
};

}  // namespace

bool ZlibRawDeflateDecoder::decode(
    const ZipRandomAccessSource& source, std::uint64_t compressed_offset,
    std::uint64_t compressed_size, std::uint64_t expected_size,
    ZipOutputSink& output, std::string& error) const {
  if (compressed_offset > source.size() ||
      compressed_size > source.size() - compressed_offset) {
    error = "Raw-DEFLATE input range is outside the ZIP source";
    return false;
  }

  InflateStream inflater;
  if (!inflater.initialize()) {
    error = "Unable to initialize zlib raw-DEFLATE stream";
    return false;
  }

  std::array<std::uint8_t, kChunkSize> input{};
  std::array<std::uint8_t, kChunkSize> decoded{};
  std::uint64_t input_loaded = 0;
  std::uint64_t output_written = 0;
  z_stream& stream = inflater.stream();

  for (;;) {
    if (stream.avail_in == 0 && input_loaded < compressed_size) {
      const std::size_t count = static_cast<std::size_t>(
          std::min<std::uint64_t>(input.size(), compressed_size - input_loaded));
      if (!source.read_at(compressed_offset + input_loaded,
                          std::span<std::uint8_t>(input.data(), count))) {
        error = "Unable to read raw-DEFLATE input";
        return false;
      }
      input_loaded += count;
      stream.next_in = input.data();
      stream.avail_in = static_cast<uInt>(count);
    }

    stream.next_out = decoded.data();
    stream.avail_out = static_cast<uInt>(decoded.size());
    const uInt input_before = stream.avail_in;
    const int result = inflate(&stream, Z_NO_FLUSH);
    const std::size_t produced = decoded.size() - stream.avail_out;
    const std::size_t consumed =
        static_cast<std::size_t>(input_before - stream.avail_in);

    if (produced > expected_size - output_written) {
      error = "Raw-DEFLATE output exceeds declared system.img size";
      return false;
    }
    if (produced != 0 &&
        !output.write(std::span<const std::uint8_t>(decoded.data(), produced))) {
      error = "Output sink rejected raw-DEFLATE data";
      return false;
    }
    output_written += produced;

    if (result == Z_STREAM_END) {
      const std::uint64_t consumed_total = input_loaded - stream.avail_in;
      if (consumed_total != compressed_size) {
        error = "Raw-DEFLATE stream has trailing or unconsumed input";
        return false;
      }
      if (output_written != expected_size) {
        error = "Raw-DEFLATE output size does not match ZIP declaration";
        return false;
      }
      return true;
    }
    if (result != Z_OK) {
      error = stream.msg != nullptr ? stream.msg : "Invalid raw-DEFLATE stream";
      return false;
    }
    if (produced == 0 && consumed == 0) {
      if (stream.avail_in == 0 && input_loaded == compressed_size) {
        error = "Raw-DEFLATE stream ended before its end marker";
      } else {
        error = "Raw-DEFLATE decoder made no progress";
      }
      return false;
    }
    if (stream.avail_in == 0 && input_loaded == compressed_size &&
        produced == 0) {
      error = "Raw-DEFLATE stream is truncated";
      return false;
    }
  }
}

}  // namespace zerodroid::gsi
