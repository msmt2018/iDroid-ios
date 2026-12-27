// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace zerodroid::gsi {

struct VintfVersion {
  unsigned int major = 0;
  unsigned int minor = 0;

  friend bool operator==(const VintfVersion&, const VintfVersion&) = default;
  friend bool operator<(const VintfVersion& left, const VintfVersion& right) {
    return left.major < right.major ||
           (left.major == right.major && left.minor < right.minor);
  }
};

struct VintfInterfaceInstance {
  std::string name;
  std::vector<std::string> instances;
};

struct VintfHalDeclaration {
  std::string name;
  std::string format;
  std::vector<VintfVersion> versions;
  std::vector<VintfInterfaceInstance> interfaces;
  bool optional = false;
};

struct VintfDeviceManifest {
  std::vector<VintfHalDeclaration> hals;
};

struct VintfFrameworkRequirement {
  std::string name;
  std::string format;
  std::vector<VintfVersion> versions;
  std::vector<VintfInterfaceInstance> interfaces;
  bool optional = false;
};

struct VintfFrameworkMatrix {
  std::vector<VintfFrameworkRequirement> hals;
};

enum class VintfIssueCode {
  kInvalidDeclaration,
  kMissingRequiredHal,
  kFormatMismatch,
  kMissingVersion,
  kMissingInterface,
  kMissingInstance,
};

struct VintfCompatibilityIssue {
  VintfIssueCode code = VintfIssueCode::kInvalidDeclaration;
  std::string hal_name;
  std::string detail;
  bool blocking = true;
};

struct VintfCompatibilityReport {
  bool compatible = false;
  std::size_t matched_hal_count = 0;
  std::vector<VintfCompatibilityIssue> issues;
};

struct VintfCompatibilityLimits {
  std::size_t maximum_hals = 4096;
  std::size_t maximum_versions_per_hal = 128;
  std::size_t maximum_interfaces_per_hal = 512;
  std::size_t maximum_instances_per_interface = 512;
  std::size_t maximum_string_bytes = 512;
};

class VintfCompatibilityChecker final {
 public:
  explicit VintfCompatibilityChecker(VintfCompatibilityLimits limits = {})
      : limits_(limits) {}

  [[nodiscard]] VintfCompatibilityReport check(
      const VintfDeviceManifest& device,
      const VintfFrameworkMatrix& framework) const;

 private:
  VintfCompatibilityLimits limits_;
};

}  // namespace zerodroid::gsi
