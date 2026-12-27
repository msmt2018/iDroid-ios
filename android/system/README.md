<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Guest system lifecycle coordinator

This module owns the mutually exclusive iOS and Android guest-system slot. It is
independent of UIKit/SwiftUI and the existing Darwin kernel implementation.
Platform UI code should call GuestSystemCoordinator::select through a narrow
native bridge and render GuestSystemSnapshot.

The coordinator prepares the target, quiesces and stops the active backend,
verifies that the active backend owns no live resources, starts the target and
waits for its backend-specific ready milestone. Selected and active modes are
committed only after readiness.

If target startup or readiness fails, the target must be stopped and verified
stopped before the previous backend is restored. If target cleanup cannot be
verified, rollback is intentionally not attempted: starting iOS beside a live
Android guest would violate the single-system resource invariant.

GuestSystemBackend is an adapter contract, not an implementation of either guest
system. The iOS adapter must wrap existing iDroid lifecycle entry points. The
Android adapter will be implemented after the ARM64 guest-kernel and Android init
runtime can reach a real ready milestone. The coordinator does not mark an
unimplemented Android backend as available.

Transitions are serialized with a dedicated transition mutex, while snapshot state
uses a separate mutex. UI readers can observe phase changes while a backend is
starting or stopping. A concurrent selection returns a busy result rather than
waiting and unexpectedly starting a second transition. Backend methods must not
call back into the coordinator. UI integrations must invoke transitions off the
main/UI thread. Backend prepare() must be validation-only and must not acquire
resources that require cleanup if the old backend cannot be quiesced.

Build independently:

    cmake -S android/system -B build/android-system
    cmake --build build/android-system
    ctest --test-dir build/android-system --output-on-failure
