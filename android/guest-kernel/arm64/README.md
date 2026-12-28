# ARM64 Guest ELF loading

This target implements the first bounded parsing stage for native ARM64 Guest
ELF images. It accepts little-endian ELF64 AArch64 ET_EXEC and ET_DYN images
and produces an immutable load plan containing PT_LOAD ranges, entry point,
and an optional PT_INTERP path.

The parser validates ELF identity and machine type, program-header table
bounds, segment file/memory sizes, alignment congruence, arithmetic overflow,
virtual-range overlap, executable entry-point coverage, writable-executable
segments, interpreter string termination, and caller-configured memory limits.

Build and run the focused tests:

```sh
cmake -S android/guest-kernel/arm64 -B build/guest-arm64 -DBUILD_TESTING=ON
cmake --build build/guest-arm64 --parallel
ctest --test-dir build/guest-arm64 --output-on-failure
```

This is not yet an executable loader. It does not allocate or map guest virtual
memory, zero BSS pages, apply relocations, resolve the interpreter, build the
initial stack or auxiliary vector, establish Bionic linker namespaces, or
transfer control to an ARM64 entry point. A successful parse is not evidence
that a guest process or Android init can run. Execution requires a separate
backend with an explicit, platform-supported syscall interception strategy;
the host Darwin/XNU syscall table remains untouched.
