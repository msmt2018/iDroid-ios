# ZeroDroid GSI image ingestion

This directory contains independent, read-only GSI archive and image ingestion
primitives. It does not mount or modify the host operating system.

## ZIP inspection and extraction

`ZipArchive::open` reads the EOCD and central directory through a bounded
random-access source. It rejects ZIP64 and multi-disk archives, encrypted
entries, unsupported general-purpose flags, unsafe member names, symbolic
links, malformed local headers, duplicate root-level `system.img` entries,
and member data that overlaps the central directory.

Only root-level `system.img` is selected. Stored members are copied in bounded
chunks. DEFLATE members use `ZlibRawDeflateDecoder`, which uses raw DEFLATE
(`inflateInit2(-MAX_WBITS)`) and validates stream termination, compressed
input consumption, and exact uncompressed size. The archive layer independently
checks the uncompressed member size and CRC32.

## Transactional import

`GsiImporter` coordinates parsing, extraction, and storage commit. A platform
must implement `GsiImportStorage` and return a temporary
`GsiImageWriteTransaction`. The transaction must write to a non-visible
temporary object, make `commit()` atomic, and make `rollback()` idempotent.
The importer invokes rollback on extraction, CRC, or commit failure. The storage
implementation must not publish a partially imported image.

The importer deliberately does not prescribe filesystem paths or platform
storage APIs. Android/iOS adapters should use app-private storage and durable
atomic replacement semantics.

## Limits and build

The archive parser caps the central directory at 16 MiB, entry count at 65,535,
filename length at 4 KiB, and root `system.img` at 16 GiB. The importer applies
an additional caller-configured image limit.

Build and run tests:

```sh
cmake -S android/gsi -B build/gsi -DBUILD_TESTING=ON
cmake --build build/gsi --parallel
ctest --test-dir build/gsi --output-on-failure
```

CMake requires zlib. The parser intentionally does not implement ZIP64, OTA
payload extraction, archive-wide extraction, or arbitrary member materializing.
Extracted bytes still require sparse-image, filesystem, build-property, VINTF,
APEX, ABI, and cryptographic provenance validation before a guest can boot.
