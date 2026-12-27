<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# iOS / Android system mode switching

## Product contract

iDroid remains one Android application with two independent guest-system backends:

- **iOS mode** runs the existing Darwin/XNU personality in \`kernel/\` and the selected
  Apple firmware profile.
- **Android mode** runs an imported, validated ARM64 Android GSI through the new
  userspace Linux/Android execution engine under \`android/\`.

The Settings entry belongs at **Settings → Device → Guest system**. It selects the
guest operating system, not the emulated Apple device profile. The existing
\`Device\` enum and \`Device.select()\` continue to describe Apple hardware/firmware
profiles only. They must not be extended with an Android pseudo-device, and
\`Kernel.switchTo(Device)\` must not be reused as the Android system switch.

The selected mode is persisted separately from the active mode. The UI must show
both values while a transition is in progress. A selection is committed as active
only after the target backend reports its own ready state.

## Runtime contract

The application owns a single foreground guest-system slot. iOS and Android must
never run concurrently in that slot. Each backend implements the same lifecycle
contract:

1. \`prepare\`: validate its immutable source image and instance metadata.
2. \`quiesce\`: reject new guest work and stop accepting new guest sessions.
3. \`stop\`: terminate guest processes and services, then close descriptors,
   sockets, mappings, thread pools, display/audio/input bridges and callbacks.
4. \`verifyStopped\`: prove that the backend has no owned process or live resource.
5. \`start\`: initialize the target backend in a fresh instance resource scope.
6. \`awaitReady\`: wait for the backend-specific ready milestone.
7. \`rollback\`: if startup fails, stop and verify the failed target before restoring
   the previous backend. Never start the previous backend beside a target that has
   not been verified stopped.

The coordinator serializes transitions. Repeated requests for the current active
mode are idempotent. A second request during a transition is rejected with a
busy result rather than racing the first transition. Process death during a
transition is recovered from a persisted transition journal; the journal never
causes two backends to start.

## UI behavior

The Guest system row shows iOS or Android, the active state, and the selected GSI
profile when Android is active. Choosing another mode opens a confirmation that
explains the current guest will be shut down. The row is disabled while firmware
installation, GSI import, or a system transition is active.

Android is selectable only when a compatible GSI is imported and the selected
runtime backend reports that it can start on this host. An unsupported backend
must be shown as unavailable; the UI must not persist Android as active or route
the app into a blank screen.

After a successful switch, the app opens the same main panel with the target
backend's display surface. Settings remains an app-level activity and must not
retain the old guest's process, service, or native resource references.

## Data and isolation

Each Android instance has an immutable source system image plus a private writable
overlay and private userdata. The iOS firmware tree and Data volume remain separate.
Switching operating systems does not convert, mount, or share one system's writable
filesystem with the other.

A backend resource scope owns every process, thread, file descriptor, mapping,
socket, service, callback, and rendering resource it creates. Closing the scope is
mandatory before another backend can become active.

The guest display/input/audio/network interfaces are host-facing contracts. The
existing iOS \`PanelLink\`, Mach IPC, and Darwin service implementations are not
Android Binder or Android HAL implementations. Shared rendering may be introduced
only behind a backend-neutral surface contract.

## Implementation boundaries

- \`kernel/\` remains the iOS Darwin personality.
- \`android/gsi/\` validates and reads GSI image containers and filesystems.
- \`android/guest-kernel/\` implements Linux/Android guest ABI behavior in userspace.
- \`android/android-runtime/\` implements Android init, properties, Binder services,
  APEX, ART, Zygote and framework startup.
- \`android/virtual-device/\` implements virtual hardware and the isolated virtual
  modem.
- \`app/src/dev/idroid/panel/SettingsActivity.java\` owns the Guest system selector.
- A dedicated system-mode coordinator owns cross-backend lifecycle transitions.
  The coordinator must not be implemented inside \`MainActivity\`.

## Current implementation status

The GSI descriptor validator and Android sparse-image reader are independent native
components. The actual Android guest kernel, Android boot sequence, system-mode
coordinator and Settings selector are not yet implemented. Until the Android backend
passes its boot-ready acceptance test, iOS remains the only selectable active mode.
