// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/vintf_compatibility_checker.h"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <utility>

namespace zerodroid::gsi {
namespace {

bool valid_text(std::string_view value, std::size_t maximum) {
  return !value.empty() && value.size() <= maximum &&
         value.find('\0') == std::string_view::npos;
}

bool valid_version(const VintfVersion& version) {
  return version.major > 0;
}

bool contains_version(const std::vector<VintfVersion>& offered,
                      const VintfVersion& required) {
  return std::find(offered.begin(), offered.end(), required) != offered.end();
}

const VintfHalDeclaration* find_hal(
    const VintfDeviceManifest& manifest, std::string_view name) {
  const auto found = std::find_if(
      manifest.hals.begin(), manifest.hals.end(),
      [name](const VintfHalDeclaration& hal) { return hal.name == name; });
  return found == manifest.hals.end() ? nullptr : &*found;
}

const VintfInterfaceInstance* find_interface(
    const std::vector<VintfInterfaceInstance>& interfaces,
    std::string_view name) {
  const auto found = std::find_if(
      interfaces.begin(), interfaces.end(),
      [name](const VintfInterfaceInstance& item) { return item.name == name; });
  return found == interfaces.end() ? nullptr : &*found;
}

bool contains_instance(const VintfInterfaceInstance& offered,
                       std::string_view required) {
  return std::find(offered.instances.begin(), offered.instances.end(),
                   required) != offered.instances.end();
}

}  // namespace

VintfCompatibilityReport VintfCompatibilityChecker::check(
    const VintfDeviceManifest& device,
    const VintfFrameworkMatrix& framework) const {
  VintfCompatibilityReport report;
  const auto add_issue = [&report](VintfIssueCode code, std::string hal,
                                   std::string detail, bool blocking) {
    report.issues.push_back(
        VintfCompatibilityIssue{code, std::move(hal), std::move(detail), blocking});
  };

  if (limits_.maximum_hals == 0 ||
      limits_.maximum_versions_per_hal == 0 ||
      limits_.maximum_interfaces_per_hal == 0 ||
      limits_.maximum_instances_per_interface == 0 ||
      limits_.maximum_string_bytes == 0) {
    add_issue(VintfIssueCode::kInvalidDeclaration, {},
              "Compatibility limits must be non-zero", true);
    return report;
  }
  if (device.hals.size() > limits_.maximum_hals ||
      framework.hals.size() > limits_.maximum_hals) {
    add_issue(VintfIssueCode::kInvalidDeclaration, {},
              "HAL count exceeds configured limit", true);
    return report;
  }

  std::set<std::string> seen_device_hals;
  for (const auto& hal : device.hals) {
    if (!valid_text(hal.name, limits_.maximum_string_bytes) ||
        !valid_text(hal.format, limits_.maximum_string_bytes) ||
        hal.versions.size() > limits_.maximum_versions_per_hal ||
        hal.interfaces.size() > limits_.maximum_interfaces_per_hal ||
        !seen_device_hals.insert(hal.name).second) {
      add_issue(VintfIssueCode::kInvalidDeclaration, hal.name,
                "Invalid or duplicate device HAL declaration", true);
      continue;
    }
    std::set<std::pair<unsigned int, unsigned int>> device_versions;
    for (const auto& version : hal.versions) {
      if (!valid_version(version) ||
          !device_versions.emplace(version.major, version.minor).second) {
        add_issue(VintfIssueCode::kInvalidDeclaration, hal.name,
                  "Device HAL contains an invalid or duplicate version", true);
      }
    }
    std::set<std::string> interface_names;
    for (const auto& interface : hal.interfaces) {
      if (!valid_text(interface.name, limits_.maximum_string_bytes) ||
          interface.instances.size() > limits_.maximum_instances_per_interface ||
          !interface_names.insert(interface.name).second) {
        add_issue(VintfIssueCode::kInvalidDeclaration, hal.name,
                  "Invalid or duplicate device HAL interface", true);
      }
      std::set<std::string> instances;
      for (const auto& instance : interface.instances) {
        if (!valid_text(instance, limits_.maximum_string_bytes) ||
            !instances.insert(instance).second) {
          add_issue(VintfIssueCode::kInvalidDeclaration, hal.name,
                    "Invalid or duplicate device HAL instance", true);
        }
      }
    }
  }

  std::set<std::string> seen_requirements;
  for (const auto& requirement : framework.hals) {
    if (!valid_text(requirement.name, limits_.maximum_string_bytes) ||
        !valid_text(requirement.format, limits_.maximum_string_bytes) ||
        requirement.versions.size() > limits_.maximum_versions_per_hal ||
        requirement.interfaces.size() > limits_.maximum_interfaces_per_hal ||
        !seen_requirements.insert(requirement.name).second) {
      add_issue(VintfIssueCode::kInvalidDeclaration, requirement.name,
                "Invalid or duplicate framework HAL requirement", true);
      continue;
    }
    std::set<std::pair<unsigned int, unsigned int>> required_versions;
    for (const auto& version : requirement.versions) {
      if (!valid_version(version) ||
          !required_versions.emplace(version.major, version.minor).second) {
        add_issue(VintfIssueCode::kInvalidDeclaration, requirement.name,
                  "Framework HAL requirement contains an invalid or duplicate version", true);
      }
    }
    std::set<std::string> required_interface_names;
    for (const auto& interface : requirement.interfaces) {
      if (!valid_text(interface.name, limits_.maximum_string_bytes) ||
          interface.instances.size() > limits_.maximum_instances_per_interface ||
          !required_interface_names.insert(interface.name).second) {
        add_issue(VintfIssueCode::kInvalidDeclaration, requirement.name,
                  "Invalid or duplicate framework HAL interface requirement", true);
      }
      std::set<std::string> required_instances;
      for (const auto& instance : interface.instances) {
        if (!valid_text(instance, limits_.maximum_string_bytes) ||
            !required_instances.insert(instance).second) {
          add_issue(VintfIssueCode::kInvalidDeclaration, requirement.name,
                    "Invalid or duplicate framework HAL instance requirement", true);
        }
      }
    }

    const VintfHalDeclaration* offered = find_hal(device, requirement.name);
    if (offered == nullptr) {
      add_issue(VintfIssueCode::kMissingRequiredHal, requirement.name,
                "Device manifest does not declare the required HAL",
                !requirement.optional);
      continue;
    }

    bool matched = true;
    if (offered->format != requirement.format) {
      add_issue(VintfIssueCode::kFormatMismatch, requirement.name,
                "HAL format differs between framework matrix and device manifest",
                !requirement.optional);
      matched = false;
    }

    if (!requirement.versions.empty()) {
      const bool has_version = std::any_of(
          requirement.versions.begin(), requirement.versions.end(),
          [&offered](const VintfVersion& version) {
            return contains_version(offered->versions, version);
          });
      if (!has_version) {
        add_issue(VintfIssueCode::kMissingVersion, requirement.name,
                  "Device HAL offers none of the required versions",
                  !requirement.optional);
        matched = false;
      }
    }

    for (const auto& required_interface : requirement.interfaces) {
      const auto* offered_interface =
          find_interface(offered->interfaces, required_interface.name);
      if (offered_interface == nullptr) {
        add_issue(VintfIssueCode::kMissingInterface, requirement.name,
                  "Missing HAL interface: " + required_interface.name,
                  !requirement.optional);
        matched = false;
        continue;
      }
      for (const auto& instance : required_interface.instances) {
        if (!contains_instance(*offered_interface, instance)) {
          add_issue(VintfIssueCode::kMissingInstance, requirement.name,
                    "Missing HAL instance: " + required_interface.name +
                        "/" + instance,
                    !requirement.optional);
          matched = false;
        }
      }
    }
    if (matched) ++report.matched_hal_count;
  }

  report.compatible = std::none_of(
      report.issues.begin(), report.issues.end(),
      [](const VintfCompatibilityIssue& issue) { return issue.blocking; });
  return report;
}

}  // namespace zerodroid::gsi
