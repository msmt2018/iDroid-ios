// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_inode_cache.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace zerodroid::gsi;

GsiGuestNodeMetadata metadata(std::uint64_t device, std::uint64_t inode,
                              std::uint64_t size) {
  GsiGuestNodeMetadata result;
  result.device = device;
  result.inode = inode;
  result.size = size;
  result.link_count = 1;
  return result;
}

void test_lookup_and_identity_isolation() {
  GsiGuestInodeCache cache(8);
  const auto first = metadata(10, 100, 4096);
  const auto second = metadata(11, 100, 8192);
  cache.insert(first);
  cache.insert(second);

  const auto found_first = cache.find({10, 100});
  const auto found_second = cache.find({11, 100});
  assert(found_first.has_value());
  assert(found_second.has_value());
  assert(found_first->size == 4096);
  assert(found_second->size == 8192);
  assert(!cache.find({10, 101}).has_value());
}

void test_lru_eviction_and_touch_order() {
  GsiGuestInodeCache cache(2);
  cache.insert(metadata(1, 1, 11));
  cache.insert(metadata(1, 2, 22));
  assert(cache.find({1, 1}).has_value());
  cache.insert(metadata(1, 3, 33));

  assert(cache.find({1, 1}).has_value());
  assert(!cache.find({1, 2}).has_value());
  assert(cache.find({1, 3}).has_value());
  assert(cache.size() == 2);
}

void test_update_in_place_and_invalidate() {
  GsiGuestInodeCache cache(4);
  cache.insert(metadata(4, 40, 100));
  cache.insert(metadata(4, 40, 200));
  const auto updated = cache.find({4, 40});
  assert(updated.has_value());
  assert(updated->size == 200);
  assert(cache.size() == 1);
  assert(cache.invalidate({4, 40}));
  assert(!cache.invalidate({4, 40}));
  assert(!cache.find({4, 40}).has_value());
}

void test_clear_and_capacity_validation() {
  bool threw = false;
  try {
    GsiGuestInodeCache invalid(0);
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  assert(threw);

  GsiGuestInodeCache cache(2);
  cache.insert(metadata(1, 1, 1));
  cache.insert(metadata(1, 2, 2));
  cache.clear();
  assert(cache.size() == 0);
  assert(cache.capacity() == 2);
}

void test_concurrent_find_insert_and_invalidate() {
  GsiGuestInodeCache cache(128);
  std::atomic<bool> failed{false};
  std::vector<std::thread> workers;
  workers.reserve(8);

  for (std::uint64_t worker = 0; worker < 8; ++worker) {
    workers.emplace_back([worker, &cache, &failed] {
      for (std::uint64_t iteration = 0; iteration < 2000; ++iteration) {
        const std::uint64_t inode = worker * 10000 + (iteration % 64) + 1;
        const GsiGuestInodeIdentity identity{worker + 1, inode};
        cache.insert(metadata(identity.device, identity.inode, iteration));
        const auto found = cache.find(identity);
        // A bounded cache may evict this entry under concurrent pressure.
        // A miss is therefore valid; any hit must still match the requested identity.
        if (found.has_value() &&
            (found->device != identity.device || found->inode != identity.inode)) {
          failed.store(true, std::memory_order_relaxed);
        }
        if ((iteration % 7) == 0) {
          (void)cache.invalidate(identity);
        }
      }
    });
  }

  for (auto& worker : workers) worker.join();
  assert(!failed.load(std::memory_order_relaxed));
  assert(cache.size() <= cache.capacity());
}

}  // namespace

int main() {
  test_lookup_and_identity_isolation();
  test_lru_eviction_and_touch_order();
  test_update_in_place_and_invalidate();
  test_clear_and_capacity_validation();
  test_concurrent_find_insert_and_invalidate();
  return 0;
}
