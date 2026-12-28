// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_guest_dentry_cache.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace zerodroid::gsi;

GsiGuestDentryKey key(std::uint64_t mount, std::uint64_t device,
                      std::uint64_t parent, std::string name) {
  return GsiGuestDentryKey{mount, device, parent, std::move(name)};
}

GsiGuestNodeMetadata metadata(std::uint64_t device, std::uint64_t inode,
                              std::uint64_t size) {
  GsiGuestNodeMetadata result;
  result.device = device;
  result.inode = inode;
  result.size = size;
  result.link_count = 1;
  return result;
}

void test_positive_negative_and_identity_isolation() {
  GsiGuestDentryCache cache(8);
  const auto positive = key(1, 10, 100, "init");
  const auto negative = key(1, 10, 100, "missing");
  cache.insert_positive(positive, metadata(10, 200, 4096));
  cache.insert_negative(negative);

  const auto found = cache.find(positive);
  const auto absent = cache.find(negative);
  assert(found.has_value() && found->metadata.has_value());
  assert(found->metadata->inode == 200);
  assert(absent.has_value() && !absent->metadata.has_value());
  assert(!cache.find(key(2, 10, 100, "init")).has_value());
  assert(!cache.find(key(1, 11, 100, "init")).has_value());
  assert(!cache.find(key(1, 10, 101, "init")).has_value());
}

void test_mount_instance_prevents_reuse_aliasing() {
  GsiGuestDentryCache cache(4);
  cache.insert_positive(key(41, 7, 9, "system"), metadata(7, 50, 1));
  cache.insert_positive(key(42, 7, 9, "system"), metadata(7, 60, 2));
  const auto first = cache.find(key(41, 7, 9, "system"));
  const auto second = cache.find(key(42, 7, 9, "system"));
  assert(first.has_value() && first->metadata->inode == 50);
  assert(second.has_value() && second->metadata->inode == 60);
}

void test_lru_eviction_and_touch_order() {
  GsiGuestDentryCache cache(2);
  const auto first = key(1, 1, 1, "a");
  const auto second = key(1, 1, 1, "b");
  const auto third = key(1, 1, 1, "c");
  cache.insert_negative(first);
  cache.insert_negative(second);
  assert(cache.find(first).has_value());
  cache.insert_negative(third);
  assert(cache.find(first).has_value());
  assert(!cache.find(second).has_value());
  assert(cache.find(third).has_value());
  assert(cache.size() == 2);
}

void test_update_and_invalidation() {
  GsiGuestDentryCache cache(4);
  const auto entry = key(3, 4, 5, "bin");
  cache.insert_positive(entry, metadata(4, 6, 10));
  cache.insert_positive(entry, metadata(4, 7, 20));
  const auto updated = cache.find(entry);
  assert(updated.has_value() && updated->metadata->inode == 7);
  assert(updated->metadata->size == 20);
  assert(cache.invalidate(entry));
  assert(!cache.invalidate(entry));
  assert(!cache.find(entry).has_value());
}

void test_parent_and_mount_invalidation() {
  GsiGuestDentryCache cache(8);
  cache.insert_negative(key(1, 2, 3, "a"));
  cache.insert_positive(key(1, 2, 3, "b"), metadata(2, 4, 5));
  cache.insert_negative(key(1, 2, 8, "c"));
  cache.insert_negative(key(2, 2, 3, "d"));
  assert(cache.invalidate_parent(1, 2, 3) == 2);
  assert(!cache.find(key(1, 2, 3, "a")).has_value());
  assert(cache.find(key(1, 2, 8, "c")).has_value());
  assert(cache.find(key(2, 2, 3, "d")).has_value());
  cache.clear();
  assert(cache.size() == 0);
}

void test_validation_and_capacity() {
  bool zero_capacity_rejected = false;
  try {
    GsiGuestDentryCache invalid(0);
  } catch (const std::invalid_argument&) {
    zero_capacity_rejected = true;
  }
  assert(zero_capacity_rejected);

  GsiGuestDentryCache cache(2);
  const std::vector<std::string> invalid_names{"", ".", "..", "a/b", "a\\b",
                                                std::string("a\0b", 3)};
  for (const auto& name : invalid_names) {
    bool rejected = false;
    try {
      cache.insert_negative(key(1, 1, 1, name));
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    assert(rejected);
  }
  bool invalid_mount_rejected = false;
  try {
    cache.insert_negative(key(0, 1, 1, "valid"));
  } catch (const std::invalid_argument&) {
    invalid_mount_rejected = true;
  }
  assert(invalid_mount_rejected);
}

void test_concurrent_operations() {
  GsiGuestDentryCache cache(128);
  std::atomic<bool> failed{false};
  std::vector<std::thread> workers;
  workers.reserve(8);
  for (std::uint64_t worker = 0; worker < 8; ++worker) {
    workers.emplace_back([worker, &cache, &failed] {
      for (std::uint64_t iteration = 0; iteration < 1500; ++iteration) {
        const auto entry = key(worker + 1, worker + 10,
                               (iteration % 8) + 1,
                               "node-" + std::to_string(iteration % 32));
        if ((iteration & 1U) == 0) {
          cache.insert_positive(entry,
                                metadata(worker + 10, iteration + 1, iteration));
        } else {
          cache.insert_negative(entry);
        }
        const auto found = cache.find(entry);
        // Other workers can evict this key from the bounded LRU between insert and
        // lookup. A miss is valid; a positive hit must retain the worker's device.
        if (found.has_value() && found->metadata.has_value() &&
            found->metadata->device != worker + 10) {
          failed.store(true, std::memory_order_relaxed);
        }
        if ((iteration % 11) == 0) {
          (void)cache.invalidate(entry);
        }
        if ((iteration % 97) == 0) {
          (void)cache.invalidate_parent(worker + 1, worker + 10,
                                        (iteration % 8) + 1);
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
  test_positive_negative_and_identity_isolation();
  test_mount_instance_prevents_reuse_aliasing();
  test_lru_eviction_and_touch_order();
  test_update_and_invalidation();
  test_parent_and_mount_invalidation();
  test_validation_and_capacity();
  test_concurrent_operations();
  return 0;
}
