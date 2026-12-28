// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/sha256.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {
using zerodroid::gsi::Sha256;

std::string hash(std::string_view input) {
  Sha256 digest;
  digest.update(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(input.data()), input.size()));
  return digest.finish();
}

void test_standard_vectors() {
  assert(hash("") ==
         "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  assert(hash("abc") ==
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  assert(hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

void test_padding_boundary_and_chunked_updates() {
  const std::string input =
      "0123456789abcdef0123456789abcdef0123456789abcdef01234567";
  assert(input.size() == 56);
  assert(hash(input) ==
         "67e4026bfbe6f1cd3f40518f324bcdf4426ae00faf5a0cddeae67a0e60ecf665");

  Sha256 one_shot;
  const auto bytes = std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(input.data()), input.size());
  one_shot.update(bytes);
  const auto expected = one_shot.finish();

  Sha256 chunked;
  chunked.update(bytes.first(1));
  chunked.update(bytes.subspan(1, 54));
  chunked.update(bytes.last(1));
  assert(chunked.finish() == expected);
}

void test_million_a() {
  const std::array<std::uint8_t, 1000> chunk = [] {
    std::array<std::uint8_t, 1000> value{};
    value.fill(static_cast<std::uint8_t>('a'));
    return value;
  }();
  Sha256 digest;
  for (int i = 0; i < 1000; ++i) digest.update(chunk);
  assert(digest.finish() ==
         "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

}  // namespace

int main() {
  test_standard_vectors();
  test_padding_boundary_and_chunked_updates();
  test_million_a();
  return 0;
}
