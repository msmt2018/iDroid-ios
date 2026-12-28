# ZeroDroid Android Userspace Kernel and GSI Runtime Architecture

Status: initial architecture baseline  
Target repository: `msmt2018/iDroid-ios`  
Target branch: `feat/userspace-android-gki-engine`

## 1. Objective

Add an independent Android Guest execution personality to the existing iDroid codebase. The new personality targets ARM64 Android GSI distributions and reconstructs the Linux/Android kernel interfaces required by the Guest userspace inside an ordinary Android application process.

The first execution backend is a native ARM64 userspace engine. Guest instructions execute on the host ARM64 CPU; selected Guest syscalls are trapped and implemented or translated by the userspace kernel runtime. This is not a full Linux kernel running at EL1 and must not be described as a genuine GKI Guest Kernel.

A separate optional native-kernel backend may later run an actual GKI kernel through a device-supported hypervisor interface such as AVF/KVM. It is not a dependency of the userspace backend and cannot be promised on arbitrary retail devices.

## 2. Repository integration boundary

The existing `kernel/` directory is iDroid's XNU personality (`ikernel`). It implements Darwin/BSD syscalls, Mach traps, Mach IPC/MIG, kqueue, IOKit and related iOS behavior. It remains intact.

The Android personality must live in a separate root-level `android/` tree. It must not add Android syscall meanings to Darwin dispatch tables, reuse Mach IPC as Binder, or make the existing `ikernel` depend on Android Guest code.

Reusable host mechanisms may be extracted behind explicit contracts only when a second implementation demonstrates that the abstraction is valid. Initial integration should use separate targets and separate tests.

## 3. Terminology and non-negotiable distinctions

- **GSI** is the Android system image: the generic Android framework/userspace partition. It is not a bootable device by itself and does not contain a complete virtual device.
- **GKI** is a Linux kernel image built from Android Common Kernel sources, with a generic core and associated GKI modules. Vendor modules interact with it through a versioned KMI. A GSI does not imply that a particular GKI binary or vendor module set is present.
- **Userspace Kernel Engine** implements the Guest Linux/Android kernel ABI and Android kernel-facing behavior in userspace. It does not load Linux kernel modules, control EL1 page tables, service real hardware interrupts, or replace the host kernel.
- **Native Guest Kernel Engine** is a future, optional backend for an actual Guest kernel where hardware, OS image format, API access and permissions allow it.

The architecture must expose the execution backend and its capability level in every VM descriptor and diagnostic report.

## 4. Supported image scope

The importer targets ARM64 GSI system images from:
- Google Android GSI releases, including Preview/Beta artifacts when separately marked.
- AOSP GSI releases.
- PixelOS and other AOSP-derived distributions only when they publish a GSI-compatible system image and its required metadata.

The importer is image-format driven, not brand-name driven. A distribution is not considered compatible merely because its name contains Android or Pixel.

Initial image container support:
- GSI ZIP archives containing a recognized system image and metadata.
- Raw partition images.
- Android sparse images.
- ext4 system images.
- EROFS images when the selected reader supports the required features.
- Additional wrapper formats only when their partition metadata can be validated without executing vendor installers.

Do not turn this into a general OEM firmware installer. Factory images, fastboot/flash packages, recovery installers, device-specific bootloader packages and arbitrary vendor firmware are out of scope. A wrapper such as an OTA payload may be supported only as a read-only container from which a validated GSI partition can be extracted.

The source image is immutable. Import produces a content-addressed, verified image record and a separate writable overlay/data store.

## 5. Android version model

Target Android 8 through Android 18, ARM64 first. Version support is evidence-based, not inferred from a version number.

Android 8.x is a legacy compatibility family and must not be assumed to share the same Treble/GSI boot contract as Android 9+. Android 18 Preview/Beta and Stable images are distinct compatibility targets.

Do not hardcode one GKI branch per Android release. The Android platform release, API level, ACK/GKI kernel branch, KMI generation, image build fingerprint and VINTF level are separate attributes. The importer must derive the values from image metadata and manifests where possible. Unknown values remain unknown rather than being guessed.

Each compatibility profile records:
- Android release label, API level and preview codename.
- Build fingerprint, security patch level and ABI.
- Treble/VINTF declarations and framework compatibility matrix.
- init and boot configuration features.
- Bionic/linker namespace configuration.
- APEX manifests and activation requirements.
- ART module/runtime version.
- Property area format and property service expectations.
- Binder device/protocol expectations.
- Required HAL instances and interface versions.
- Filesystem and partition metadata.
- Known unsupported features and test evidence.

## 6. Layered architecture

```text
Android Host App
  |
  +-- VM Manager / Instance Registry / Lifecycle
  |
  +-- GSI Importer and Analyzer
  |     +-- archive readers
  |     +-- sparse/raw image readers
  |     +-- ext4/EROFS readers
  |     +-- build.prop / APEX / VINTF analyzers
  |     +-- immutable image store + writable overlays
  |
  +-- Guest Runtime Orchestrator
  |     |
  |     +-- Userspace Kernel Engine (primary)
  |     |     +-- ARM64 ELF loader and execution entry
  |     |     +-- syscall interception and dispatcher
  |     |     +-- process/thread/signal runtime
  |     |     +-- virtual memory and futex runtime
  |     |     +-- FD/VFS/path/credential runtime
  |     |     +-- epoll/eventfd/timerfd/socket runtime
  |     |     +-- Binder driver/daemon semantics
  |     |     +-- ashmem/memfd/sync/property interfaces
  |     |
  |     +-- Android Userspace Runtime
  |     |     +-- first-stage and second-stage init
  |     |     +-- linker namespaces and APEX
  |     |     +-- property service
  |     |     +-- servicemanager and hwservicemanager
  |     |     +-- ART / Zygote
  |     |     +-- SystemServer / PackageManager / installd
  |     |     +-- Guest SELinux policy enforcement model
  |     |
  |     +-- ZeroDroid Virtual Device
  |           +-- VINTF and virtual vendor services
  |           +-- radio/RIL and virtual modem
  |           +-- display/gralloc/composer/input
  |           +-- audio/camera/sensors/location
  |           +-- block/storage/power/thermal
  |           +-- network and DNS
  |
  +-- Host Bridges
        +-- graphics/GLES/Vulkan
        +-- audio
        +-- input
        +-- network
        +-- public Android telephony bridge (optional)
        +-- logs and diagnostics

Optional, independent backend:
  Native Guest Kernel Engine -> AVF/KVM or another explicitly supported hypervisor
```

## 7. Guest kernel compatibility requirements

The userspace engine is an ABI implementation, not a collection of syscall name stubs. Every syscall has an explicit policy:
- PASS_THROUGH only when host semantics and security are demonstrably compatible.
- EMULATE for Guest-owned state or virtual kernel objects.
- REDIRECT for paths and resources rooted in the Guest instance.
- TRANSLATE when ABI structures, flags, errors or semantics differ.
- DENY for operations that would cross the host security boundary.
- UNSUPPORTED with deterministic errno and diagnostics.

Required subsystem contracts:
- ARM64 syscall ABI, signal frame and restart semantics.
- Guest PID/TID and process groups, fork/clone/exec/wait semantics.
- Thread lifecycle, TLS, robust futexes and priority behavior.
- Guest virtual address space, mmap/mprotect/mremap and shared mappings.
- Per-instance FD table, open-file descriptions, poll/epoll and descriptor passing.
- VFS mount namespace, path traversal, permissions, links and xattrs.
- Guest UID/GID/capability model that never grants host privileges.
- procfs/sysfs/devfs views generated from the virtual device model.
- Binder object, transaction, reference, death-notification, FD-transfer and thread-pool semantics.
- Android ashmem/memfd, sync fences and property-area semantics.
- Android-specific ioctl and device interfaces discovered from supported GSI builds.

No operation may claim success without implementing its observable behavior. Unsupported ioctls and syscalls must fail closed and be covered by tests.

## 8. Boot, ART and package lifecycle

Boot is an explicit state machine:
1. Validate image and compatibility profile.
2. Create isolated instance storage, mount graph and virtual devices.
3. Initialize kernel-facing ABI services and Guest properties.
4. Start first-stage init.
5. Establish the Guest root, virtual mounts and security policy.
6. Start second-stage init and APEX activation.
7. Start servicemanager/hwservicemanager and required virtual HAL services.
8. Start Zygote and ART.
9. Start SystemServer.
10. Start SurfaceFlinger and the virtual display stack.
11. Reach Launcher-ready only after PackageManager and core services pass health checks.

ART is Guest software from the imported GSI/APEX set. Do not substitute the host Android ART runtime. Support the Guest's linker namespaces, APEX mounts, classpath, dex2oat/artd workflow and runtime properties according to the detected release profile.

APK installation is implemented through Guest PackageManager/installd/vold semantics and per-instance package/data storage. An APK being copied into a directory is not equivalent to a successful package installation. Validate signatures, ABI, manifest requirements, data isolation, dex optimization and launch lifecycle.

## 9. Virtual radio and baseband boundary

A GSI does not supply a complete device-specific modem/baseband firmware stack. The userspace backend therefore provides a **virtual modem**, not a claim to emulate arbitrary proprietary radio firmware.

The virtual modem exposes the Guest-facing Radio HAL/RIL contracts and per-instance state:
- SIM/eSIM profile metadata and subscription state.
- Registration and signal state.
- Voice-call state machine.
- SMS state machine.
- Data-call state and network interface binding.
- Operator identity, roaming and radio power.
- Emergency-call behavior represented honestly as unsupported unless a lawful host bridge is explicitly available.

Default mode is fully synthetic and isolated. An optional host telephony bridge may use only documented Android APIs and granted permissions. It must not access modem device nodes, vendor RIL sockets, private baseband protocols or another app's telephony state. No Guest operation may silently transmit over the physical modem.

Virtual hardware is capability-negotiated per instance. CPU, memory, storage, display, GPU, input, audio, camera, sensors, location, power, thermal and radio devices each have a versioned descriptor and explicit lifecycle.

## 10. Security and isolation

- The host Android app sandbox, SELinux and seccomp remain authoritative.
- No Root, setuid helper, kernel module, hidden API privilege escalation or host policy bypass is part of the userspace design.
- Guest UID/GID, capabilities, mounts, PIDs, properties, Binder namespace, package data and device state are per instance.
- Guest SELinux policy cannot be loaded into the host kernel by an ordinary app. Implement a Guest policy evaluator/label model at the virtual kernel and service boundaries; document the coverage and gaps.
- GSI system images remain read-only. All mutations go to per-instance overlays and userdata.
- Every FD, mapping, thread, socket, GPU resource and service belongs to an instance-owned resource scope and is released on VM shutdown.
- Multiple instances must not share mutable Guest kernel state.

## 11. Test and acceptance levels

- A0: archive and image metadata are parsed correctly; corrupt/truncated images are rejected.
- A1: raw/sparse image readers and filesystem readers pass fixture and fuzz tests.
- A2: ARM64 Guest ELF loader executes controlled test programs.
- A3: syscall, memory, process, thread, signal and FD conformance tests pass.
- A4: Guest property and Binder self-tests pass.
- A5: unmodified GSI first-stage/second-stage init reaches a stable service state.
- A6: ART and Zygote start; SystemServer remains healthy.
- A7: PackageManager installs and launches a test APK.
- A8: SurfaceFlinger, display and input work.
- A9: virtual radio, network, audio, storage and sensors pass their declared capability tests.
- A10: per-release regression suite passes for the exact image fingerprint.

A milestone is not complete merely because a shell or one ELF executable starts. Android version support is reported per image fingerprint and per acceptance level.

## 12. Development order

1. Repository and license audit; document source provenance and subsystem contracts.
2. GSI importer, read-only image abstraction, sparse parser and metadata analyzer.
3. ARM64 ELF execution baseline and isolated Guest address-space contract.
4. Syscall dispatcher, FD/VFS, process/thread/signal and memory runtime.
5. Binder, property area, ashmem/memfd and Android device ABI.
6. init, mount graph, linker namespaces and APEX.
7. ART, Zygote, SystemServer and PackageManager.
8. VINTF, virtual vendor, HAL and virtual modem.
9. SurfaceFlinger, Gralloc, graphics transport, input and host presentation.
10. Audio, network, storage, camera, sensors, power and multi-instance lifecycle.
11. Android 8–18 image compatibility matrix and release qualification.

## 13. Source and licensing policy

Follow the repository's `AGENTS.md` and `CONTRIBUTING.md`. Keep the existing iDroid GPL-3.0-or-later source boundary. Do not copy code from proprietary firmware, vendor binaries, or incompatible upstream projects. Android/AOSP interface behavior may be studied and implemented with documented provenance; imported upstream code must retain its license and notices and be reviewed for compatibility.

This document is an architecture baseline. It does not claim that any GSI version currently boots in this repository.


## 14. ARM64 ELF loader baseline

The independent `android/guest-kernel/arm64` target now contains a bounded
ELF64 little-endian AArch64 program-header parser. It accepts ET_EXEC and
ET_DYN images and produces a load plan rather than mapping or executing memory.
It validates the ELF identity and machine, header/table bounds, PT_LOAD file
and memory extents, alignment, segment overlap, executable entry-point
coverage, W^X, interpreter path shape, and configured memory limits.

This is the first loader stage only. It does not yet map guest pages, apply
relocations, resolve `PT_INTERP`, build the initial stack/auxv, establish
Bionic linker namespaces, or transfer control to guest instructions. A load
plan is not evidence that an Android binary can execute.
