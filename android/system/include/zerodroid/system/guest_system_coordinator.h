// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
namespace zerodroid::system {
enum class GuestSystemMode { kIos, kAndroid };
enum class TransitionPhase { kStable, kQuiescingPrevious, kStoppingPrevious, kVerifyingPreviousStopped, kStartingTarget, kWaitingForTargetReady, kRollingBackTarget, kRestoringPrevious, kFailed };
enum class TransitionError { kNone, kBusy, kTargetUnavailable, kQuiesceFailed, kStopFailed, kPreviousStillRunning, kTargetStartFailed, kTargetNotReady, kTargetStopFailed, kTargetStillRunning, kRollbackFailed };
struct BackendResult {
  bool success = false;
  std::string detail;
  [[nodiscard]] static BackendResult ok();
  [[nodiscard]] static BackendResult fail(std::string detail);
};
class GuestSystemBackend {
 public:
  virtual ~GuestSystemBackend() = default;
  [[nodiscard]] virtual GuestSystemMode mode() const noexcept = 0;
  [[nodiscard]] virtual bool available() const noexcept = 0;
  [[nodiscard]] virtual BackendResult prepare() noexcept = 0;
  [[nodiscard]] virtual BackendResult quiesce() noexcept = 0;
  [[nodiscard]] virtual BackendResult stop() noexcept = 0;
  [[nodiscard]] virtual bool verify_stopped() const noexcept = 0;
  [[nodiscard]] virtual BackendResult start() noexcept = 0;
  [[nodiscard]] virtual BackendResult await_ready() noexcept = 0;
};
struct GuestSystemSnapshot {
  GuestSystemMode selected = GuestSystemMode::kIos;
  GuestSystemMode active = GuestSystemMode::kIos;
  TransitionPhase phase = TransitionPhase::kStable;
  TransitionError last_error = TransitionError::kNone;
  std::string detail;
  std::uint64_t generation = 0;
};
struct TransitionResult {
  bool success = false;
  TransitionError error = TransitionError::kNone;
  GuestSystemSnapshot snapshot;
};
class GuestSystemCoordinator final {
 public:
  GuestSystemCoordinator(GuestSystemBackend& ios_backend, GuestSystemBackend& android_backend, GuestSystemMode initially_active);
  GuestSystemCoordinator(const GuestSystemCoordinator&) = delete;
  GuestSystemCoordinator& operator=(const GuestSystemCoordinator&) = delete;
  [[nodiscard]] TransitionResult select(GuestSystemMode target) noexcept;
  [[nodiscard]] GuestSystemSnapshot snapshot() const;
 private:
  [[nodiscard]] GuestSystemBackend& backend(GuestSystemMode mode) noexcept;
  [[nodiscard]] TransitionResult finish_failure(TransitionError error, std::string detail) noexcept;
  GuestSystemBackend& ios_backend_;
  GuestSystemBackend& android_backend_;
  std::mutex transition_mutex_;
  mutable std::mutex state_mutex_;
  GuestSystemSnapshot state_;
};
[[nodiscard]] std::string_view to_string(GuestSystemMode mode) noexcept;
[[nodiscard]] std::string_view to_string(TransitionPhase phase) noexcept;
[[nodiscard]] std::string_view to_string(TransitionError error) noexcept;
}  // namespace zerodroid::system
