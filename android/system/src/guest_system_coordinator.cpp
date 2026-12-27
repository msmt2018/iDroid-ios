// SPDX-License-Identifier: GPL-3.0-or-later
#include "zerodroid/system/guest_system_coordinator.h"
#include <utility>
namespace zerodroid::system {
BackendResult BackendResult::ok() { return BackendResult{true, {}}; }
BackendResult BackendResult::fail(std::string detail) { return BackendResult{false, std::move(detail)}; }
GuestSystemCoordinator::GuestSystemCoordinator(GuestSystemBackend& ios_backend, GuestSystemBackend& android_backend, GuestSystemMode initially_active)
    : ios_backend_(ios_backend), android_backend_(android_backend) {
  state_.selected = initially_active;
  state_.active = initially_active;
}
GuestSystemBackend& GuestSystemCoordinator::backend(GuestSystemMode mode) noexcept {
  return mode == GuestSystemMode::kIos ? ios_backend_ : android_backend_;
}
TransitionResult GuestSystemCoordinator::finish_failure(TransitionError error, std::string detail) noexcept {
  std::lock_guard<std::mutex> lock(state_mutex_);
  state_.phase = TransitionPhase::kFailed;
  state_.last_error = error;
  state_.detail = std::move(detail);
  ++state_.generation;
  return TransitionResult{false, error, state_};
}
TransitionResult GuestSystemCoordinator::select(GuestSystemMode target) noexcept {
  std::unique_lock<std::mutex> transition_lock(transition_mutex_, std::try_to_lock);
  if (!transition_lock.owns_lock()) {
    const GuestSystemSnapshot current = snapshot();
    return TransitionResult{false, TransitionError::kBusy, current};
  }

  GuestSystemSnapshot initial = snapshot();
  if (initial.phase != TransitionPhase::kStable) {
    return TransitionResult{false, TransitionError::kBusy, initial};
  }
  if (target == initial.active) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_.selected = target;
    state_.last_error = TransitionError::kNone;
    state_.detail.clear();
    return TransitionResult{true, TransitionError::kNone, state_};
  }

  GuestSystemBackend& previous = backend(initial.active);
  GuestSystemBackend& next = backend(target);
  if (!next.available()) {
    initial.last_error = TransitionError::kTargetUnavailable;
    initial.detail = "target backend is unavailable";
    return TransitionResult{false, initial.last_error, initial};
  }

  BackendResult result = next.prepare();
  if (!result.success) {
    initial.last_error = TransitionError::kTargetStartFailed;
    initial.detail = result.detail;
    return TransitionResult{false, initial.last_error, initial};
  }

  const auto set_phase = [this](TransitionPhase phase) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_.phase = phase;
  };

  set_phase(TransitionPhase::kQuiescingPrevious);
  result = previous.quiesce();
  if (!result.success) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_.phase = TransitionPhase::kStable;
    state_.last_error = TransitionError::kQuiesceFailed;
    state_.detail = result.detail;
    return TransitionResult{false, state_.last_error, state_};
  }

  set_phase(TransitionPhase::kStoppingPrevious);
  result = previous.stop();
  if (!result.success) return finish_failure(TransitionError::kStopFailed, result.detail);

  set_phase(TransitionPhase::kVerifyingPreviousStopped);
  if (!previous.verify_stopped()) {
    return finish_failure(TransitionError::kPreviousStillRunning,
                          "previous backend still owns live resources");
  }

  set_phase(TransitionPhase::kStartingTarget);
  result = next.start();
  if (!result.success) {
    set_phase(TransitionPhase::kRollingBackTarget);
    const BackendResult stopped = next.stop();
    if (!stopped.success) {
      return finish_failure(TransitionError::kTargetStopFailed,
                            "target start failed and partial target could not be stopped: " +
                                stopped.detail);
    }
    if (!next.verify_stopped()) {
      return finish_failure(TransitionError::kTargetStillRunning,
                            "target start failed but target still owns live resources");
    }
    set_phase(TransitionPhase::kRestoringPrevious);
    const BackendResult restored = previous.start();
    if (!restored.success) {
      return finish_failure(TransitionError::kRollbackFailed,
                            "target start failed; previous backend restart failed: " +
                                restored.detail);
    }
    const BackendResult ready = previous.await_ready();
    if (!ready.success) {
      return finish_failure(TransitionError::kRollbackFailed,
                            "previous backend restarted but did not become ready: " +
                                ready.detail);
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_.phase = TransitionPhase::kStable;
    state_.last_error = TransitionError::kTargetStartFailed;
    state_.detail = result.detail;
    ++state_.generation;
    return TransitionResult{false, state_.last_error, state_};
  }

  set_phase(TransitionPhase::kWaitingForTargetReady);
  result = next.await_ready();
  if (!result.success) {
    set_phase(TransitionPhase::kRollingBackTarget);
    const BackendResult stopped = next.stop();
    if (!stopped.success) {
      return finish_failure(TransitionError::kTargetStopFailed,
                            "target failed readiness and could not be stopped: " +
                                stopped.detail);
    }
    if (!next.verify_stopped()) {
      return finish_failure(TransitionError::kTargetStillRunning,
                            "target failed readiness but still owns live resources");
    }
    set_phase(TransitionPhase::kRestoringPrevious);
    const BackendResult restored = previous.start();
    if (!restored.success) {
      return finish_failure(TransitionError::kRollbackFailed,
                            "previous backend restart failed: " + restored.detail);
    }
    const BackendResult ready = previous.await_ready();
    if (!ready.success) {
      return finish_failure(TransitionError::kRollbackFailed,
                            "previous backend did not become ready: " + ready.detail);
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_.phase = TransitionPhase::kStable;
    state_.last_error = TransitionError::kTargetNotReady;
    state_.detail = result.detail;
    ++state_.generation;
    return TransitionResult{false, state_.last_error, state_};
  }

  std::lock_guard<std::mutex> lock(state_mutex_);
  state_.selected = target;
  state_.active = target;
  state_.phase = TransitionPhase::kStable;
  state_.last_error = TransitionError::kNone;
  state_.detail.clear();
  ++state_.generation;
  return TransitionResult{true, TransitionError::kNone, state_};
}
GuestSystemSnapshot GuestSystemCoordinator::snapshot() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return state_;
}
std::string_view to_string(GuestSystemMode mode) noexcept {
  switch (mode) { case GuestSystemMode::kIos: return "ios"; case GuestSystemMode::kAndroid: return "android"; }
  return "unknown";
}
std::string_view to_string(TransitionPhase phase) noexcept {
  switch (phase) {
    case TransitionPhase::kStable: return "stable";
    case TransitionPhase::kQuiescingPrevious: return "quiescing_previous";
    case TransitionPhase::kStoppingPrevious: return "stopping_previous";
    case TransitionPhase::kVerifyingPreviousStopped: return "verifying_previous_stopped";
    case TransitionPhase::kStartingTarget: return "starting_target";
    case TransitionPhase::kWaitingForTargetReady: return "waiting_for_target_ready";
    case TransitionPhase::kRollingBackTarget: return "rolling_back_target";
    case TransitionPhase::kRestoringPrevious: return "restoring_previous";
    case TransitionPhase::kFailed: return "failed";
  }
  return "unknown";
}
std::string_view to_string(TransitionError error) noexcept {
  switch (error) {
    case TransitionError::kNone: return "none";
    case TransitionError::kBusy: return "busy";
    case TransitionError::kTargetUnavailable: return "target_unavailable";
    case TransitionError::kQuiesceFailed: return "quiesce_failed";
    case TransitionError::kStopFailed: return "stop_failed";
    case TransitionError::kPreviousStillRunning: return "previous_still_running";
    case TransitionError::kTargetStartFailed: return "target_start_failed";
    case TransitionError::kTargetNotReady: return "target_not_ready";
    case TransitionError::kTargetStopFailed: return "target_stop_failed";
    case TransitionError::kTargetStillRunning: return "target_still_running";
    case TransitionError::kRollbackFailed: return "rollback_failed";
  }
  return "unknown";
}
}  // namespace zerodroid::system
