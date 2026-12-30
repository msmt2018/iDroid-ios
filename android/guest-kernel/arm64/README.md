# ARM64 Guest ELF loading

This target implements bounded ARM64 ELF parsing, immutable image snapshots, page-level load planning, and
a host-independent guest address-space execution contract.

The ELF parser accepts little-endian ELF64 AArch64 ET_EXEC and ET_DYN images.
It validates ELF identity, program-header bounds, segment sizes and alignment,
address overflow, virtual-range overlap, executable entry-point coverage,
writable-executable segments, interpreter strings, and configured memory
limits. It derives the program-header runtime address only when the complete
table is contained in a file-backed PT_LOAD range.

The load-map builder applies a caller-selected ET_DYN load bias and produces
page mappings, effective page permissions, and exact BSS zero-fill ranges. It
rejects overlapping segment memory ranges, incompatible shared-page file
backing, W+X page permissions, address overflow, and configured span/page
limits.

The image layer creates an immutable, bounded in-memory snapshot and exposes checked exact reads. `Arm64ElfImage::copy_of` copies the caller-provided byte span and enforces a configurable maximum image size. It currently copies the supplied bytes; it is not yet a file-backed or streaming GSI image source, so callers must enforce an appropriate image-size budget before copying.

`Arm64ElfLoadTransaction` is single-use: it transitions from idle through parsed, planned, reserved, and loaded, or to failed. Explicit `close()` releases the loaded reservation and moves it to closed. A failed transaction is terminal and must be replaced rather than retried. The load transaction coordinates parsing, page-map planning, exact address reservation, page mapping, BSS initialization, and final permissions. Any failure releases the reservation and mapped pages; a successful transaction retains the reservation until explicit close or destruction.

The guest address-space layer provides exact page-aligned reservations and a
backend contract for page mapping, zeroing, protection, and unmapping. Mapping
is transactional: a failed page map or BSS zero operation unmaps all pages
mapped by that load attempt. Reservations are move-only RAII objects and
release their pages and address ranges on close or destruction. No Darwin/XNU
or Linux host memory API is embedded in this layer.

Build and run the focused tests:

```sh
cmake -S android/guest-kernel/arm64 -B build/guest-arm64 -DBUILD_TESTING=ON
cmake --build build/guest-arm64 --parallel
ctest --test-dir build/guest-arm64 --output-on-failure
```

This is not yet a complete executable loader. The platform backend still needs
to be implemented and selected. PT_INTERP loading, dynamic relocations, TLS,
initial stack and auxiliary vector construction, Bionic linker namespaces,
process/thread setup, syscall mediation, and transfer of control to an ARM64
entry point remain separate stages. A successful parse, map plan, or fake
backend test is not evidence that Android init or a complete GSI can run.
