// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_partition_import_storage.h"
#include "zerodroid/gsi/gsi_partition_set_manifest.h"
#include "zerodroid/gsi/sha256.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace zerodroid::gsi {
namespace {

class UniqueFd final {
 public:
  UniqueFd() = default;
  explicit UniqueFd(int value) : value_(value) {}
  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;
  UniqueFd(UniqueFd&& other) noexcept : value_(other.release()) {}
  UniqueFd& operator=(UniqueFd&& other) noexcept {
    if (this != &other) reset(other.release());
    return *this;
  }
  ~UniqueFd() { reset(); }
  [[nodiscard]] int get() const noexcept { return value_; }
  [[nodiscard]] explicit operator bool() const noexcept { return value_ >= 0; }
  [[nodiscard]] int release() noexcept {
    const int result = value_;
    value_ = -1;
    return result;
  }
  void reset(int value = -1) noexcept {
    if (value_ >= 0) ::close(value_);
    value_ = value;
  }

 private:
  int value_ = -1;
};

std::string system_error(std::string_view operation) {
  return std::string(operation) + ": " + std::strerror(errno);
}

bool valid_partition_name(std::string_view name) noexcept {
  return name == "system" || name == "vendor" || name == "system_ext" ||
         name == "product" || name == "odm";
}

bool valid_generation_name(std::string_view name) noexcept {
  if (name.size() < 8 || name.substr(0, 4) != "set-") return false;
  return std::all_of(name.begin() + 4, name.end(), [](unsigned char value) {
    return (value >= '0' && value <= '9') || value == '-';
  });
}

bool write_all(int fd, const std::uint8_t* bytes, std::size_t length,
               std::string& error) {
  std::size_t written = 0;
  while (written < length) {
    const ssize_t count = ::write(fd, bytes + written, length - written);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      error = system_error("write");
      return false;
    }
    written += static_cast<std::size_t>(count);
  }
  return true;
}

bool ensure_directory(int parent_fd, const char* name, std::string& error) {
  const bool created = ::mkdirat(parent_fd, name, 0700) == 0;
  if (!created && errno != EEXIST) {
    error = system_error("mkdirat");
    return false;
  }
  UniqueFd directory(::openat(parent_fd, name,
                              O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!directory) {
    error = system_error("openat directory");
    return false;
  }
  if (created && ::fsync(parent_fd) != 0) {
    error = system_error("fsync parent directory after mkdirat");
    return false;
  }
  return true;
}

std::atomic_uint64_t g_transaction_sequence{1};

std::string make_generation_name() {
  return "set-" + std::to_string(static_cast<unsigned long long>(::getpid())) +
         "-" + std::to_string(g_transaction_sequence.fetch_add(
                     1, std::memory_order_relaxed));
}

std::string digest_source(const GuestImageSource& source, std::string& error) {
  Sha256 digest;
  std::array<std::uint8_t, 64U * 1024U> buffer{};
  std::uint64_t offset = 0;
  while (offset < source.size()) {
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
        buffer.size(), source.size() - offset));
    if (!source.read_at(offset, buffer.data(), count, error)) return {};
    digest.update(std::span<const std::uint8_t>(buffer.data(), count));
    offset += count;
  }
  error.clear();
  return digest.finish();
}

class PosixFileImageSource final : public GuestImageSource {
 public:
  PosixFileImageSource(UniqueFd fd, std::uint64_t size)
      : fd_(std::move(fd)), size_(size) {}

  std::uint64_t size() const noexcept override { return size_; }

  bool read_at(std::uint64_t offset, void* destination, std::size_t length,
               std::string& error) const override {
    if (offset > size_ || length > size_ - offset ||
        offset > static_cast<std::uint64_t>(
                     std::numeric_limits<off_t>::max())) {
      error = "Image read is outside the committed partition";
      return false;
    }
    auto* output = static_cast<std::uint8_t*>(destination);
    std::size_t completed = 0;
    while (completed < length) {
      const auto position = offset + completed;
      if (position > static_cast<std::uint64_t>(
                         std::numeric_limits<off_t>::max())) {
        error = "Image offset exceeds platform file range";
        return false;
      }
      const ssize_t count = ::pread(
          fd_.get(), output + completed, length - completed,
          static_cast<off_t>(position));
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) {
        error = count == 0 ? "Unexpected end of partition image"
                           : system_error("pread");
        return false;
      }
      completed += static_cast<std::size_t>(count);
    }
    return true;
  }

 private:
  UniqueFd fd_;
  std::uint64_t size_;
};

class PosixPartitionSetSnapshot final
    : public GsiGuestPartitionSetSnapshot {
 public:
  PosixPartitionSetSnapshot(UniqueFd generation_fd, std::string generation,
                           std::vector<GsiPartitionManifestEntry> descriptors)
      : generation_fd_(std::move(generation_fd)),
        generation_(std::move(generation)),
        descriptors_(std::move(descriptors)) {
    for (const auto& descriptor : descriptors_) partitions_.push_back(descriptor.partition_name);
  }

  std::string_view generation_id() const noexcept override {
    return generation_;
  }

  const std::vector<std::string>& partition_names() const noexcept override {
    return partitions_;
  }

  const std::vector<GsiPartitionManifestEntry>& partition_descriptors() const noexcept override {
    return descriptors_;
  }

  std::unique_ptr<GuestImageSource> open_partition(
      std::string_view partition_name, std::string& error) const override {
    if (!valid_partition_name(partition_name) ||
        std::find(partitions_.begin(), partitions_.end(), partition_name) ==
            partitions_.end()) {
      error = "Partition is not present in the pinned guest generation";
      return nullptr;
    }
    const std::string name(partition_name);
    UniqueFd image(::openat(generation_fd_.get(), name.c_str(),
                            O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (!image) {
      error = system_error("open pinned guest partition");
      return nullptr;
    }
    struct stat status {};
    if (::fstat(image.get(), &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < 0) {
      error = "Pinned guest partition is not a regular file";
      return nullptr;
    }
    error.clear();
    return std::make_unique<PosixFileImageSource>(
        std::move(image), static_cast<std::uint64_t>(status.st_size));
  }

 private:
  UniqueFd generation_fd_;
  std::string generation_;
  std::vector<std::string> partitions_;
  std::vector<GsiPartitionManifestEntry> descriptors_;
};

class PosixPartitionSetTransaction final
    : public GsiPartitionSetWriteTransaction {
 public:
  struct PartitionState {
    std::uint64_t expected_size = 0;
    std::uint64_t written_size = 0;
    FilesystemFormat filesystem_format = FilesystemFormat::kUnknown;
    std::string expected_sha256;
    Sha256 digest;
    UniqueFd file;
  };

  PosixPartitionSetTransaction(UniqueFd root_fd, UniqueFd staging_fd,
                               UniqueFd sets_fd, UniqueFd generation_fd,
                               std::string generation,
                               std::map<std::string, PartitionState> partitions)
      : root_fd_(std::move(root_fd)),
        staging_fd_(std::move(staging_fd)),
        sets_fd_(std::move(sets_fd)),
        generation_fd_(std::move(generation_fd)),
        generation_(std::move(generation)),
        partitions_(std::move(partitions)) {}

  ~PosixPartitionSetTransaction() override { rollback_set(); }

  bool write_partition(std::string_view partition_name,
                       std::span<const std::uint8_t> bytes,
                       std::string& error) override {
    if (finished_) {
      error = "Partition-set transaction is already finished";
      return false;
    }
    const auto found = partitions_.find(std::string(partition_name));
    if (found == partitions_.end()) {
      error = "Partition is not part of this transaction";
      return false;
    }
    auto& state = found->second;
    if (bytes.size() > state.expected_size -
                           std::min(state.expected_size, state.written_size)) {
      error = "Partition write exceeds its declared image size";
      return false;
    }
    if (!bytes.empty() &&
        !write_all(state.file.get(), bytes.data(), bytes.size(), error)) {
      return false;
    }
    state.digest.update(bytes);
    state.written_size += bytes.size();
    return true;
  }

  bool commit_set(std::string& error) override {
    if (finished_) {
      error = "Partition-set transaction is already finished";
      return false;
    }
    std::vector<GsiPartitionManifestEntry> manifest_entries;
    manifest_entries.reserve(partitions_.size());
    for (auto& [name, state] : partitions_) {
      if (state.written_size != state.expected_size) {
        error = name + ": staged byte count does not match the declared size";
        return false;
      }
      const std::string actual_digest = state.digest.finish();
      if (actual_digest != state.expected_sha256) {
        error = name + ": staged SHA-256 does not match the import descriptor";
        return false;
      }
      manifest_entries.push_back({name, state.expected_size,
                                  state.filesystem_format, actual_digest});
      if (::fsync(state.file.get()) != 0) {
        error = system_error("fsync partition");
        return false;
      }
      state.file.reset();
    }
    std::string manifest_contents;
    if (!GsiPartitionSetManifest::encode(manifest_entries, manifest_contents, error)) return false;
    UniqueFd manifest(::openat(generation_fd_.get(), "MANIFEST",
                               O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (!manifest) { error = system_error("create partition manifest"); return false; }
    if (!write_all(manifest.get(), reinterpret_cast<const std::uint8_t*>(manifest_contents.data()), manifest_contents.size(), error) ||
        ::fsync(manifest.get()) != 0) {
      if (error.empty()) error = system_error("fsync partition manifest");
      return false;
    }
    manifest.reset();
    if (::fsync(generation_fd_.get()) != 0) {
      error = system_error("fsync staging generation");
      return false;
    }
    if (::renameat(staging_fd_.get(), generation_.c_str(),
                   sets_fd_.get(), generation_.c_str()) != 0) {
      error = system_error("publish generation directory");
      return false;
    }
    moved_to_sets_ = true;
    if (::fsync(sets_fd_.get()) != 0) {
      error = system_error("fsync generations directory");
      return false;
    }

    const std::string temporary = "CURRENT.tmp." + generation_;
    UniqueFd pointer(::openat(root_fd_.get(), temporary.c_str(),
                              O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC |
                                  O_NOFOLLOW,
                              0600));
    if (!pointer) {
      error = system_error("create current pointer");
      return false;
    }
    const std::string contents = generation_ + "\n";
    if (!write_all(pointer.get(),
                   reinterpret_cast<const std::uint8_t*>(contents.data()),
                   contents.size(), error)) {
      ::unlinkat(root_fd_.get(), temporary.c_str(), 0);
      return false;
    }
    if (::fsync(pointer.get()) != 0) {
      error = system_error("fsync current pointer");
      ::unlinkat(root_fd_.get(), temporary.c_str(), 0);
      return false;
    }
    pointer.reset();
    if (::renameat(root_fd_.get(), temporary.c_str(), root_fd_.get(),
                   "CURRENT") != 0) {
      error = system_error("atomically replace current pointer");
      ::unlinkat(root_fd_.get(), temporary.c_str(), 0);
      return false;
    }

    // Once CURRENT has been renamed, the new set is visible. A subsequent
    // directory fsync failure cannot safely be reported as an uncommitted
    // transaction because readers may already have opened the new generation.
    published_ = true;
    finished_ = true;
    (void)::fsync(root_fd_.get());
    error.clear();
    return true;
  }

  void rollback_set() noexcept override {
    if (finished_ || published_) return;
    for (auto& [name, state] : partitions_) {
      (void)name;
      state.file.reset();
      (void)::unlinkat(generation_fd_.get(), name.c_str(), 0);
    }
    (void)::unlinkat(generation_fd_.get(), "MANIFEST", 0);
    generation_fd_.reset();
    if (moved_to_sets_) {
      (void)::unlinkat(sets_fd_.get(), generation_.c_str(), AT_REMOVEDIR);
    } else {
      (void)::unlinkat(staging_fd_.get(), generation_.c_str(), AT_REMOVEDIR);
    }
    finished_ = true;
  }

 private:
  UniqueFd root_fd_;
  UniqueFd staging_fd_;
  UniqueFd sets_fd_;
  UniqueFd generation_fd_;
  std::string generation_;
  std::map<std::string, PartitionState> partitions_;
  bool moved_to_sets_ = false;
  bool published_ = false;
  bool finished_ = false;
};

}  // namespace

PosixGsiPartitionSetStorage::PosixGsiPartitionSetStorage(
    std::string root_directory)
    : root_directory_(std::move(root_directory)) {}

std::unique_ptr<GsiPartitionSetWriteTransaction>
PosixGsiPartitionSetStorage::begin_partition_set(
    const std::vector<GsiPartitionSetTransactionDescriptor>& partitions,
    std::string& error) {
  if (root_directory_.empty() || partitions.empty()) {
    error = "A storage root and at least one partition are required";
    return nullptr;
  }
  std::map<std::string, PosixPartitionSetTransaction::PartitionState> states;
  for (const auto& partition : partitions) {
    if (!valid_partition_name(partition.partition_name) ||
        partition.image_size_bytes == 0 ||
        partition.sha256.size() != 64 ||
        !std::all_of(partition.sha256.begin(), partition.sha256.end(),
                     [](unsigned char value) {
                       return std::isxdigit(value) != 0;
                     })) {
      error = "Partition descriptor contains an invalid name, size or digest";
      return nullptr;
    }
    if (!states.emplace(
             partition.partition_name,
             PosixPartitionSetTransaction::PartitionState{
                 partition.image_size_bytes, 0, partition.filesystem_format,
                 partition.sha256, Sha256{}, UniqueFd{}})
             .second) {
      error = "Partition descriptors contain duplicate names";
      return nullptr;
    }
  }

  UniqueFd root(::open(root_directory_.c_str(),
                       O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!root) {
    error = system_error("open storage root");
    return nullptr;
  }
  if (!ensure_directory(root.get(), "staging", error) ||
      !ensure_directory(root.get(), "sets", error)) {
    return nullptr;
  }
  UniqueFd staging(::openat(root.get(), "staging",
                            O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  UniqueFd sets(::openat(root.get(), "sets",
                         O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!staging || !sets) {
    error = system_error("open storage directories");
    return nullptr;
  }

  std::string generation;
  bool generation_created = false;
  constexpr std::size_t kMaximumGenerationNameAttempts = 64;
  for (std::size_t attempt = 0;
       attempt < kMaximumGenerationNameAttempts; ++attempt) {
    generation = make_generation_name();
    if (::mkdirat(staging.get(), generation.c_str(), 0700) == 0) {
      generation_created = true;
      break;
    }
    if (errno != EEXIST) {
      error = system_error("create staging generation");
      return nullptr;
    }
  }
  if (!generation_created) {
    error = "Could not allocate a unique staging generation name";
    return nullptr;
  }
  if (::fsync(staging.get()) != 0) {
    error = system_error("fsync staging directory after generation creation");
    (void)::unlinkat(staging.get(), generation.c_str(), AT_REMOVEDIR);
    return nullptr;
  }
  UniqueFd generation_fd(::openat(
      staging.get(), generation.c_str(),
      O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!generation_fd) {
    error = system_error("open staging generation");
    ::unlinkat(staging.get(), generation.c_str(), AT_REMOVEDIR);
    return nullptr;
  }

  for (auto& [name, state] : states) {
    state.file.reset(::openat(generation_fd.get(), name.c_str(),
                              O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC |
                                  O_NOFOLLOW,
                              0600));
    if (!state.file) {
      error = system_error("create partition staging file");
      for (auto& [created_name, created] : states) {
        created.file.reset();
        (void)::unlinkat(generation_fd.get(), created_name.c_str(), 0);
      }
      generation_fd.reset();
      (void)::unlinkat(staging.get(), generation.c_str(), AT_REMOVEDIR);
      return nullptr;
    }
  }

  error.clear();
  return std::make_unique<PosixPartitionSetTransaction>(
      std::move(root), std::move(staging), std::move(sets),
      std::move(generation_fd), generation, std::move(states));
}

std::unique_ptr<GsiGuestPartitionSetSnapshot>
PosixGsiPartitionSetStorage::open_current_set(std::string& error) const {
  if (root_directory_.empty()) {
    error = "Storage root is empty";
    return nullptr;
  }
  UniqueFd root(::open(root_directory_.c_str(),
                       O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!root) {
    error = system_error("open storage root");
    return nullptr;
  }
  UniqueFd pointer(::openat(root.get(), "CURRENT",
                            O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
  if (!pointer) {
    error = system_error("open current generation pointer");
    return nullptr;
  }
  struct stat pointer_status {};
  if (::fstat(pointer.get(), &pointer_status) != 0 ||
      !S_ISREG(pointer_status.st_mode) || pointer_status.st_size < 0 ||
      pointer_status.st_size > 127) {
    error = "Current generation pointer is not a bounded regular file";
    return nullptr;
  }
  std::array<std::uint8_t, 128> contents{};
  std::size_t length = 0;
  while (length < contents.size()) {
    const ssize_t count = ::read(pointer.get(), contents.data() + length,
                                 contents.size() - length);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0) {
      error = system_error("read current generation pointer");
      return nullptr;
    }
    if (count == 0) break;
    length += static_cast<std::size_t>(count);
  }
  if (length == contents.size()) {
    error = "Current generation pointer exceeds its limit";
    return nullptr;
  }
  std::string generation(reinterpret_cast<const char*>(contents.data()), length);
  if (!generation.empty() && generation.back() == '\n') generation.pop_back();
  if (!valid_generation_name(generation)) {
    error = "Current generation pointer is malformed";
    return nullptr;
  }

  UniqueFd sets(::openat(root.get(), "sets",
                         O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!sets) {
    error = system_error("open generations directory");
    return nullptr;
  }
  UniqueFd generation_fd(::openat(sets.get(), generation.c_str(),
                                  O_RDONLY | O_DIRECTORY | O_CLOEXEC |
                                      O_NOFOLLOW));
  if (!generation_fd) {
    error = system_error("open current generation");
    return nullptr;
  }

  UniqueFd manifest_fd(::openat(generation_fd.get(), "MANIFEST",
                                O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
  if (!manifest_fd) {
    error = system_error("open committed partition manifest");
    return nullptr;
  }
  struct stat manifest_status {};
  if (::fstat(manifest_fd.get(), &manifest_status) != 0 ||
      !S_ISREG(manifest_status.st_mode) || manifest_status.st_size <= 0 ||
      manifest_status.st_size > 2048) {
    error = "Committed partition manifest is not a bounded regular file";
    return nullptr;
  }
  std::string manifest_contents(static_cast<std::size_t>(manifest_status.st_size), '\0');
  std::size_t manifest_read = 0;
  while (manifest_read < manifest_contents.size()) {
    const ssize_t count = ::read(manifest_fd.get(), manifest_contents.data() + manifest_read,
                                 manifest_contents.size() - manifest_read);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      error = count == 0 ? "Unexpected end of partition manifest"
                         : system_error("read partition manifest");
      return nullptr;
    }
    manifest_read += static_cast<std::size_t>(count);
  }
  std::vector<GsiPartitionManifestEntry> descriptors;
  if (!GsiPartitionSetManifest::decode(manifest_contents, descriptors, error)) return nullptr;

  std::vector<std::string> actual_names;
  for (const auto& descriptor : descriptors) {
    struct stat status {};
    if (::fstatat(generation_fd.get(), descriptor.partition_name.c_str(),
                  &status, AT_SYMLINK_NOFOLLOW) != 0) {
      error = system_error("inspect manifest partition");
      return nullptr;
    }
    if (!S_ISREG(status.st_mode) || status.st_size < 0 ||
        static_cast<std::uint64_t>(status.st_size) != descriptor.image_size_bytes) {
      error = descriptor.partition_name + ": committed file size/type disagrees with manifest";
      return nullptr;
    }
    UniqueFd image(::openat(generation_fd.get(), descriptor.partition_name.c_str(),
                            O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (!image) {
      error = system_error("open partition for manifest verification");
      return nullptr;
    }
    PosixFileImageSource source(std::move(image), descriptor.image_size_bytes);
    const std::string actual_digest = digest_source(source, error);
    if (!error.empty()) return nullptr;
    if (actual_digest != descriptor.sha256) {
      error = descriptor.partition_name + ": committed SHA-256 disagrees with manifest";
      return nullptr;
    }
    actual_names.push_back(descriptor.partition_name);
  }

  DIR* directory = ::fdopendir(::dup(generation_fd.get()));
  if (directory == nullptr) {
    error = system_error("enumerate committed generation");
    return nullptr;
  }
  bool unexpected_entry = false;
  while (dirent* entry = ::readdir(directory)) {
    const std::string_view name(entry->d_name);
    if (name == "." || name == ".." || name == "MANIFEST") continue;
    if (std::find(actual_names.begin(), actual_names.end(), name) == actual_names.end()) {
      unexpected_entry = true;
      break;
    }
  }
  ::closedir(directory);
  if (unexpected_entry) {
    error = "Committed generation contains an unlisted entry";
    return nullptr;
  }
  error.clear();
  return std::make_unique<PosixPartitionSetSnapshot>(
      std::move(generation_fd), std::move(generation), std::move(descriptors));
}

std::unique_ptr<GuestImageSource>
PosixGsiPartitionSetStorage::open_current_partition(
    std::string_view partition_name, std::string& error) const {
  auto snapshot = open_current_set(error);
  if (!snapshot) return nullptr;
  return snapshot->open_partition(partition_name, error);
}

}  // namespace zerodroid::gsi
