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

## Evidence-based Android metadata analysis

`GsiImageAnalyzer` reads bounded build properties and framework VINTF XML
through the read-only `GsiMetadataSource` interface. It extracts
`ro.build.version.release`, `ro.build.version.sdk`, build fingerprint,
ARM64 ABI declarations, Treble enablement, and framework VINTF manifest or
compatibility-matrix evidence. The API level is parsed independently from the
release string; it is never guessed from the Android marketing version.

The analyzer rejects conflicting duplicate properties, malformed property
records, oversized metadata, missing release/API evidence, non-ARM64 images,
and missing or malformed framework VINTF metadata. `VintfMetadataValidator`
performs bounded structural XML validation: expected root, matching element
nesting, duplicate attributes, quoted attribute values, entity references,
comments, and document completeness. It rejects DTDs and non-predefined entities.
This is not an Android VINTF XSD/schema or compatibility-semantic validator;
those checks must be performed against the virtual device manifest before boot
acceptance.

Treble plus framework VINTF evidence indicates GSI compatibility but does not
cryptographically prove that an artifact is an official GSI. Distribution,
image provenance, filesystem format, partition identity, and SHA-256 must be
established by separate import and verification stages. Do not copy caller
provided boolean claims into the validated descriptor.

## Framework and device VINTF compatibility

`VintfCompatibilityChecker` compares normalized framework compatibility-matrix
requirements against normalized device-manifest HAL declarations. It checks
HAL package names, transport formats, declared versions, interfaces, and
required instances. Missing optional HAL requirements are reported as
non-blocking; missing required HAL capabilities block compatibility.

The checker accepts normalized C++ models rather than parsing XML itself.
A platform metadata adapter must first parse and validate the framework
compatibility matrix and the virtual device manifest, then construct these
models. The checker currently implements a conservative exact-version
intersection policy; it does not yet implement the complete Android libvintf
matching rules, kernel-level requirements, XML schema validation, or
compatibility-matrix level semantics. Do not use this report alone as proof
that an arbitrary GSI is bootable.

## Read-only filesystem image probing

`GuestFilesystemImageProbe` recognizes ext4 and EROFS by reading their
superblocks through the `GuestImageSource` random-access interface. It checks
the filesystem magic, supported block-size range, non-zero block count,
64-bit ext4 block-count feature, arithmetic overflow, configured maximum
filesystem size, and that the declared filesystem extent fits inside the image.
No host mount, write operation, or privileged filesystem access is performed.

This is image identification and superblock sanity checking only. It does not
provide directory traversal, inode decoding, extents, compression, encryption,
verity, or file reads. A separate read-only filesystem implementation is
required before the runtime can inspect build properties or VINTF files inside
ext4/EROFS images.


## VINTF XML to normalized models

`VintfModelParser` converts bounded device-manifest and framework
compatibility-matrix XML into the normalized models consumed by
`VintfCompatibilityChecker`. It validates root type, HAL format, scalar names,
versions, interfaces, instances, optional requirements, and configured count
and text limits. AIDL integer versions are normalized to major/minor pairs
with minor zero.

This parser is deliberately conservative. It rejects version ranges,
`regex-instance`, `fqname`, native HAL declarations with versions, duplicate
attributes, unknown formats, and declarations the current normalized model
cannot represent. AOSP VINTF supports richer version-range and matching
semantics; rejecting those forms prevents a false-positive compatibility
decision. This parser is not a replacement for Android `libvintf` or
`assemble_vintf`, and successful parsing is not proof of bootability.


## Read-only EROFS reader

`ErofsReader` supports core-format EROFS images with 4 KiB-style power-of-two
blocks, compact and extended inodes, inline xattr area skipping, flat-plain
file data, flat-inline tail data, directory enumeration, and absolute-path
lookup. `ErofsMetadataSource` adapts the reader to `GsiMetadataSource`, so
`GsiImageAnalyzer` can inspect build properties and framework VINTF files
directly from an opened EROFS image.

The reader bounds every inode, xattr, flat-data, and inline-tail access
against the filesystem size declared by the superblock, not merely the
containing source length (which may include trailing partition/container
bytes). Inline tails must remain within their metadata block. Their physical
offset is captured during inode decoding so reads do not re-fetch and
re-interpret inode metadata. The metadata adapter handles zero-length files
without constructing a string from an empty vector's data pointer.

The reader fails closed on incompatible superblock features, extended
superblock slots, compressed superblocks, non-core directory block sizing,
compressed/chunk-based inode layouts, invalid offsets, unsafe path components,
and configured size/count limit violations. It does not implement EROFS
compression, chunk indexes, multi-device images, 48-bit addressing, metabox,
symlink traversal, or xattr decoding. When `EROFS_FEATURE_COMPAT_SB_CHKSUM`
is set, the reader verifies the superblock-block CRC32C using the Linux kernel
seed and covered byte range; a mismatch is rejected.
The reader is read-only and never mounts the image.

The EROFS on-disk layout follows the EROFS project's Core On-disk Format and
Linux `fs/erofs/erofs_fs.h`; the current parser intentionally supports only
the documented core subset. A successful metadata read is not a bootability
or official-image provenance guarantee.

## CRC32C primitive

`crc32c` implements the raw reflected Castagnoli CRC32C state transition used
by the Linux kernel API. It accepts an explicit seed, applies no final XOR,
and supports incremental continuation across discontiguous buffers. Its test
checks the Linux raw-state result for the standard `123456789` vector and
incremental equivalence. This is a checksum primitive only; it does not by
itself enable ext4 `metadata_csum` images.

## Read-only ext4 reader

`Ext4Reader` reads the primary ext4 superblock, group descriptor table,
inode table records, extent trees, directory entries, and bounded regular-file
contents through `GuestImageSource`. It supports extent-based files, 32-bit
and 64-bit block addresses, flex_bg inode-table locations, ordinary linear
directories, and read-only enumeration of htree-indexed directories by scanning
their logical blocks (without performing hash-based lookup). `Ext4MetadataSource` adapts it to
`GsiMetadataSource`; the native test fixture exercises
`GsiImageAnalyzer` against build properties and VINTF metadata stored inside
an ext4 image.

The reader verifies ext4 `metadata_csum` CRC32C for the superblock,
group descriptors, Linux-created inode records, linear directory leaf blocks,
HTree root/interior index blocks, and external extent-tree blocks. It supports
both UUID-derived checksum seeds and the `INCOMPAT_CSUM_SEED` superblock seed.
Directory, HTree, and extent checksum tails are validated before metadata is
used. Extent and HTree checksums use the inode checksum seed (filesystem seed,
inode number, and inode generation); HTree checksums cover the active index
entries and reserved checksum-tail word, while extent-tree checksums cover the
extent block excluding its trailing checksum word. The implementation follows
the Linux raw CRC32C state convention and fails closed on malformed tails,
unsupported checksum type, or checksum mismatch.

HTree directories are enumerated by bounded sequential block scanning rather
than hash-based lookup. Root and interior index blocks are checksum-verified
and skipped as directory-entry sources; leaf blocks are verified using their
ordinary directory checksum tails. Bitmap checksums are not read or verified
because this reader does not consume allocation bitmaps.
It also rejects images requiring journal recovery, legacy GDT checksums,
meta_bg descriptor placement, bigalloc, inline data, encryption, fs-verity,
orphan-file recovery, MMP, and unknown incompatible or read-only-compatible
features. It requires extent-based inode mapping and does not follow symlinks.
The reader does not mount or modify the image.

The ext4 layout is based on the Linux kernel ext4 on-disk documentation and
upstream `fs/ext4/ext4.h` / `fs/ext4/ext4_extents.h` structures. The reader is
a bounded metadata extraction primitive, not a full ext4 implementation or a
proof that an image is safe or bootable.


## Guest mount namespace path isolation

`GsiGuestMountCoordinator` mounts present partitions read-only in dependency
order and unmounts them in reverse order. `GsiGuestMountNamespace` builds a
logical guest path map only from the coordinator's mounted-partition snapshot.
Guest paths such as `/system/bin/linker64` resolve to a partition identity,
its fixed backend mount point, and a partition-relative path.

The namespace accepts only the supported partition names and the canonical
mount point `/guest/<partition-name>`. A caller cannot supply a host path such
as `/etc`, substitute another partition's root, or select a nested mount root.
Guest path normalization rejects non-absolute paths, parent traversal,
backslashes, embedded NULs, overlong paths, and references to partitions that
are not mounted. Repeated separators and current-directory components are
normalized.

This is lexical routing, not a secure file-open implementation. The eventual
platform file-access backend must resolve each relative component beneath an
already-open partition root, refuse symlink following (or prove the resolved
descriptor remains beneath that root), use descriptor-relative operations, and
avoid check-then-open races. The namespace must never be treated as a substitute
for those filesystem-level controls.


## Descriptor-relative guest file access

`GsiGuestFileAccess` turns the logical mount namespace into a read-only file
access boundary. The platform adapter supplies one already-open directory file
descriptor for each mounted partition. The access object duplicates and owns
those descriptors, validates that each is a directory, and requires an exact
one-to-one mapping with the namespace's mounted partitions.

A guest absolute path is first routed through `GsiGuestMountNamespace`.
The resulting partition-relative path is then opened from that partition's
directory descriptor using component-by-component `openat`. Every component
is opened with `O_NOFOLLOW`; intermediate components additionally require
`O_DIRECTORY`. The final target must be a regular file. This rejects
symlinks (including symlinks that would point outside the partition), traversal,
directories, special files, and cross-partition path substitution without
resolving a host pathname.

Returned file handles own their descriptors independently of the access
object and support bounded positional reads with `pread`. The implementation
does not provide writes, directory enumeration, symlink following, or
mounting. The platform must obtain the root descriptors from the actual
read-only guest mount and keep that mount alive while file handles are in use;
this layer does not itself prove that a supplied descriptor came from the
intended mount.




## Read-only guest VFS

`GsiGuestVfs` exposes a small read-only guest filesystem surface over the
descriptor-relative file-access boundary. It supports opening regular files
and listing directory entries under the logical guest paths. Directory
traversal uses `openat` with `O_DIRECTORY | O_NOFOLLOW`; enumeration uses
`fdopendir` and `readdir`, and each entry is classified with
`fstatat(AT_SYMLINK_NOFOLLOW)`. Symbolic links are reported as link entries
but are never followed. Results are sorted by name and capped at 65,536
entries per directory. Invalid names, failed metadata inspection, and
enumeration errors fail the entire listing.

The VFS is read-only. It does not implement writes, rename/unlink, symlink
resolution, Unix ownership/mode emulation, Android permissions, SELinux
policy, mount operations, or persistent file descriptors across guest mount
teardown. The platform must keep the mounted partition alive while the VFS
and returned file handles are in use.



## Guest node metadata

The VFS exposes bounded node metadata through `stat_path`. It reports the
native descriptor-backed node type, device and inode identifiers, mode,
UID/GID, link count, size, and modification time in seconds. The final
component is inspected with `fstatat(AT_SYMLINK_NOFOLLOW)`; intermediate
components are opened as no-follow directories. A symbolic link can therefore
be identified as a link, but its target is never resolved. Partition roots are
queried with `fstat` on the already-open root descriptor.

These values describe the host-mounted filesystem view supplied by the
platform adapter. They are not yet Android guest UID/GID translation,
capability, ACL, SELinux, inode-generation, or mount-namespace semantics.



## Guest process file descriptor table

`GsiGuestProcessFdTable` provides a process-scoped descriptor namespace over
the read-only VFS. It allocates descriptors from a configurable minimum,
supports read-only file and directory open, sequential file read, positional
file read, directory-entry iteration, seek for regular files, close,
duplicate, duplicate-to, close-on-exec, and close-all. Directory handles own
`DIR*` streams through RAII, validate each entry with `fstatat(AT_SYMLINK_NOFOLLOW)`,
and enforce the same 65,536-entry limit. Directory `dup` descriptors share one
open-file description and therefore one serialized enumeration cursor. `GsiGuestFdStat`
reports descriptor kind explicitly; regular-file `offset` is a byte offset,
while directory `offset` and `size` remain zero and
`directory_entries_read` reports the number of validated entries returned by
the shared cursor. This count is diagnostic progress, not a seek cookie and
cannot be used to rewind or resume enumeration. A separately opened directory
has an independent cursor. File read/seek operations reject directory
descriptors and directory iteration rejects regular-file descriptors. Duplicated descriptors
share one open-file description and therefore share the sequential file offset;
`pread` does not mutate that offset. Descriptor-table operations are protected
by a table mutex, while each open-file description has its own offset mutex.
File handles are reference-counted so a concurrent read that has already
looked up a descriptor can finish safely after another thread closes that
descriptor.

This is a userspace contract layer, not yet a complete Linux syscall ABI.
It does not implement writable opens, pipes, sockets, device nodes, poll/epoll,
fcntl flags beyond close-on-exec, fork inheritance, exec image replacement,
or per-process resource limits. `duplicate_to` follows `dup2` close-on-exec semantics and always clears
that flag on the replaced descriptor. The caller must invoke `close_on_exec`
at the exec transition and `close_all` at process teardown. The table's VFS
must outlive the table.



## Guest inode identity cache

`GsiGuestInodeCache` stores node metadata under the pair of native device and
inode identifiers. It uses a bounded least-recently-used index, updates an
existing identity in place, and exposes explicit per-identity invalidation and
whole-cache clearing. Lookup, insertion, invalidation, and clearing are
serialized by an internal mutex. The cache capacity must be greater than zero.

The identity is scoped to the mounted filesystem view supplied by the
platform. This cache does not synthesize inode-generation numbers, resolve
paths, validate mount provenance, or provide Linux dentry semantics. Because
the current guest VFS is read-only, callers may retain entries while the
underlying mount remains unchanged; callers must invalidate entries when a
mount is replaced or the platform detects filesystem identity changes. A
device/inode pair can be reused after unmount/remount, so cache instances
should be scoped to one mounted guest filesystem lifetime.

## Mount resource lifetime and deferred cleanup

The mount coordinator retains the image set, each block-device adapter, and each
backend mount handle as one resource set. If explicit unmount fails and the
coordinator is destroyed, it transfers the still-mounted resource set to the
backend through `retain_failed_mounts`; it does not destroy the block devices
or image set while the backend may still reference them.

Every backend implementation must provide a non-throwing retention operation
that stores the shared resource set until cleanup completes, and a
`retry_orphaned_mounts` operation that retries unmount in reverse mount order.
A resource may be removed from its set only after backend unmount succeeds.
The backend itself must outlive the coordinator and must retain orphaned sets
for as long as any underlying mount remains active. This contract prevents
coordinator destruction from invalidating block-device references; it does
not provide persistence across process termination or device reboot.


## Guest dentry metadata cache

`GsiGuestDentryCache` is a bounded, thread-safe LRU for advisory directory-entry
metadata. A key includes a non-zero mount-instance token, the parent directory's
native device/inode identity, and exactly one validated path component. The
mount token prevents an entry from a previous mount lifetime from aliasing an
inode/name pair reused by a later mount. Positive entries carry
`GsiGuestNodeMetadata`; negative entries explicitly represent a lookup that
found no child. Cache misses are distinct from negative hits.

Callers can invalidate one name, all names under one parent identity, or the
entire cache. The cache does not open files, resolve paths, follow symlinks,
authorize access, or establish mount provenance. A cache hit must never replace
the descriptor-relative `openat` traversal and `O_NOFOLLOW` checks performed
by `GsiGuestFileAccess`. The current guest filesystem view is read-only, but
mount replacement and any future namespace mutation must invalidate affected
entries. Cache instances should be owned by one mounted guest filesystem
lifetime and cleared before that lifetime ends. The cache capacity must be
greater than zero.


## VFS metadata-cache integration

Each GsiGuestVfs owns bounded inode and dentry LRU caches for one mount lifetime. A non-zero mount-instance token is assigned automatically unless the platform supplies an explicit token. Dentry keys combine that token, the parent directory device/inode identity obtained from an already-open no-follow directory descriptor, and one validated leaf name. Inode entries use the node device/inode pair.

Metadata lookup remains descriptor-backed on every request: intermediate components are opened with openat(O_DIRECTORY | O_NOFOLLOW), the parent identity is read with fstat, and the leaf is inspected with fstatat(AT_SYMLINK_NOFOLLOW). Cache hits are compared against fresh metadata before acceptance; stale entries are refreshed. The cache is advisory and never authorizes access, substitutes for traversal, or follows symlinks. This prioritizes the security boundary over avoiding metadata syscalls.

The VFS exposes cache-size inspection, clear_metadata_caches(), and invalidate_directory_entries(path). Directory listing is descriptor-backed and each returned name is re-statted with no-follow semantics before its inode and dentry metadata are cached; this avoids trusting dirent type hints and fails closed if an entry changes during enumeration. Directory invalidation first resolves the target through the descriptor-backed file-access boundary, requires it to be a directory, then removes only dentry entries matching this VFS mount token and that directory's device/inode identity. This allows a namespace mutation layer to invalidate one parent without flushing unrelated directories. It does not invalidate inode metadata. The owner must clear caches before the associated mount lifetime ends; a new VFS receives a distinct mount token by default. Explicit tokens must be unique among simultaneously live mount instances. Both cache capacities must be positive. Negative dentry caching is not used by this VFS integration because failed descriptor-backed lookups remain authoritative.


Concurrent calls through duplicated directory descriptors are serialized by
their shared open-file description. The native FD-table test runs four worker
threads against duplicated descriptors, verifies that all 128 entries are
returned exactly once, and checks that the shared diagnostic cursor count
matches the number of returned entries. This validates the userspace cursor
contract; it does not claim Linux kernel getdents ABI compatibility.
