// SPDX-License-Identifier: GPL-3.0-or-later
#include "zerodroid/system/guest_system_coordinator.h"
#include <cassert>
namespace {
using namespace zerodroid::system;
class FakeBackend final : public GuestSystemBackend {
 public:
  explicit FakeBackend(GuestSystemMode mode) : mode_(mode) {}
  GuestSystemMode mode() const noexcept override { return mode_; }
  bool available() const noexcept override { return available_; }
  BackendResult prepare() noexcept override { return prepare_ok ? BackendResult::ok() : BackendResult::fail("prepare"); }
  BackendResult quiesce() noexcept override { return quiesce_ok ? BackendResult::ok() : BackendResult::fail("quiesce"); }
  BackendResult stop() noexcept override { if (!stop_ok) return BackendResult::fail("stop"); running = false; return BackendResult::ok(); }
  bool verify_stopped() const noexcept override { return !running; }
  BackendResult start() noexcept override { running = true; if (!start_ok) return BackendResult::fail("start"); return BackendResult::ok(); }
  BackendResult await_ready() noexcept override { return ready_ok ? BackendResult::ok() : BackendResult::fail("ready"); }
  GuestSystemMode mode_;
  bool available_ = true, running = false, prepare_ok = true, quiesce_ok = true;
  bool stop_ok = true, start_ok = true, ready_ok = true;
};
void test_switch() {
  FakeBackend ios(GuestSystemMode::kIos), android(GuestSystemMode::kAndroid);
  ios.running = true;
  GuestSystemCoordinator coordinator(ios, android, GuestSystemMode::kIos);
  const auto result = coordinator.select(GuestSystemMode::kAndroid);
  assert(result.success && result.snapshot.active == GuestSystemMode::kAndroid);
  assert(!ios.running && android.running);
}
void test_unavailable() {
  FakeBackend ios(GuestSystemMode::kIos), android(GuestSystemMode::kAndroid);
  ios.running = true; android.available_ = false;
  GuestSystemCoordinator coordinator(ios, android, GuestSystemMode::kIos);
  const auto result = coordinator.select(GuestSystemMode::kAndroid);
  assert(!result.success && ios.running);
}
void test_start_failure_restores() {
  FakeBackend ios(GuestSystemMode::kIos), android(GuestSystemMode::kAndroid);
  ios.running = true; android.start_ok = false;
  GuestSystemCoordinator coordinator(ios, android, GuestSystemMode::kIos);
  const auto result = coordinator.select(GuestSystemMode::kAndroid);
  assert(!result.success && result.snapshot.active == GuestSystemMode::kIos);
  assert(!android.running && ios.running && result.snapshot.phase == TransitionPhase::kStable);
}
void test_not_ready_cleanup_then_restore() {
  FakeBackend ios(GuestSystemMode::kIos), android(GuestSystemMode::kAndroid);
  ios.running = true; android.ready_ok = false;
  GuestSystemCoordinator coordinator(ios, android, GuestSystemMode::kIos);
  const auto result = coordinator.select(GuestSystemMode::kAndroid);
  assert(!result.success && result.error == TransitionError::kTargetNotReady);
  assert(!android.running && ios.running);
}
void test_cleanup_failure_blocks_parallel_restore() {
  FakeBackend ios(GuestSystemMode::kIos), android(GuestSystemMode::kAndroid);
  ios.running = true; android.ready_ok = false; android.stop_ok = false;
  GuestSystemCoordinator coordinator(ios, android, GuestSystemMode::kIos);
  const auto result = coordinator.select(GuestSystemMode::kAndroid);
  assert(!result.success && result.error == TransitionError::kTargetStopFailed);
  assert(android.running && !ios.running);
}
void test_idempotent() {
  FakeBackend ios(GuestSystemMode::kIos), android(GuestSystemMode::kAndroid);
  ios.running = true;
  GuestSystemCoordinator coordinator(ios, android, GuestSystemMode::kIos);
  const auto result = coordinator.select(GuestSystemMode::kIos);
  assert(result.success && ios.running);
}
}
int main() {
  test_switch();
  test_unavailable();
  test_start_failure_restores();
  test_not_ready_cleanup_then_restore();
  test_cleanup_failure_blocks_parallel_restore();
  test_idempotent();
  return 0;
}
