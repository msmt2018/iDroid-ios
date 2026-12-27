// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/gsi_image_analyzer.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace zerodroid::gsi {
namespace {

std::string_view trim(std::string_view value) noexcept {
  while (!value.empty() &&
         std::isspace(static_cast<unsigned char>(value.front())) != 0) {
    value.remove_prefix(1);
  }
  while (!value.empty() &&
         std::isspace(static_cast<unsigned char>(value.back())) != 0) {
    value.remove_suffix(1);
  }
  return value;
}

bool parse_unsigned(std::string_view value, std::uint32_t& result) noexcept {
  value = trim(value);
  if (value.empty()) return false;
  const char* begin = value.data();
  const char* end = begin + value.size();
  const auto parsed = std::from_chars(begin, end, result, 10);
  return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool parse_properties(std::string_view text, std::size_t maximum_count,
                      std::map<std::string, std::string>& properties,
                      std::string& error) {
  std::size_t line_number = 0;
  std::size_t cursor = 0;
  while (cursor <= text.size()) {
    ++line_number;
    const std::size_t end = text.find('\n', cursor);
    std::string_view line = trim(text.substr(
        cursor, end == std::string_view::npos ? text.size() - cursor
                                               : end - cursor));
    if (!line.empty() && line.front() != '#' && line.front() != '!') {
      const std::size_t separator = line.find('=');
      if (separator == std::string_view::npos) {
        error = "Malformed build.prop line " + std::to_string(line_number);
        return false;
      }
      const std::string_view key = trim(line.substr(0, separator));
      const std::string_view value = trim(line.substr(separator + 1));
      if (key.empty() || key.size() > 256 || value.size() > 4096 ||
          key.find_first_of(" \t") != std::string_view::npos) {
        error = "Invalid build.prop key or value at line " +
                std::to_string(line_number);
        return false;
      }
      auto [iterator, inserted] =
          properties.emplace(std::string(key), std::string(value));
      if (!inserted && iterator->second != value) {
        error = "Conflicting duplicate build property: " + std::string(key);
        return false;
      }
      if (properties.size() > maximum_count) {
        error = "build.prop exceeds configured property-count limit";
        return false;
      }
    }
    if (end == std::string_view::npos) break;
    cursor = end + 1;
  }
  return true;
}

std::optional<std::string> property(
    const std::map<std::string, std::string>& properties,
    std::string_view key) {
  const auto found = properties.find(std::string(key));
  if (found == properties.end() || found->second.empty()) return std::nullopt;
  return found->second;
}

bool contains_abi(std::string_view list, std::string_view expected) noexcept {
  std::size_t cursor = 0;
  while (cursor <= list.size()) {
    const std::size_t end = list.find(',', cursor);
    if (trim(list.substr(cursor, end == std::string_view::npos
                                    ? list.size() - cursor
                                    : end - cursor)) == expected) {
      return true;
    }
    if (end == std::string_view::npos) break;
    cursor = end + 1;
  }
  return false;
}

bool has_xml_root(std::string_view document,
                  std::string_view root_name) noexcept {
  if (document.find("<!DOCTYPE") != std::string_view::npos ||
      document.find("<!ENTITY") != std::string_view::npos) {
    return false;
  }
  const std::size_t declaration = document.find("<?xml");
  if (declaration != std::string_view::npos) {
    const std::size_t declaration_end = document.find("?>", declaration);
    if (declaration_end == std::string_view::npos) return false;
    document.remove_prefix(declaration_end + 2);
  }
  const std::size_t root = document.find('<');
  if (root == std::string_view::npos) return false;
  document.remove_prefix(root + 1);
  if (document.starts_with("?") || document.starts_with("!")) return false;
  if (!document.starts_with(root_name)) return false;
  const std::size_t boundary = root_name.size();
  return document.size() > boundary &&
         (std::isspace(static_cast<unsigned char>(document[boundary])) != 0 ||
          document[boundary] == '>');
}

void add_evidence(GsiImageAnalysis& result, ImageEvidenceKind kind,
                 std::string path, std::string detail) {
  result.evidence.push_back(
      ImageEvidence{kind, std::move(path), std::move(detail)});
}

std::optional<std::string> read_first(
    const GsiMetadataSource& source,
    const std::vector<std::string_view>& paths, std::size_t maximum_bytes,
    std::string& last_error, std::string& selected_path) {
  for (const std::string_view path : paths) {
    std::string error;
    auto content = source.read_text_file(path, maximum_bytes, error);
    if (content.has_value()) {
      selected_path = std::string(path);
      return content;
    }
    if (!error.empty()) last_error = std::move(error);
  }
  return std::nullopt;
}

}  // namespace

bool GsiImageAnalysis::usable_for_descriptor_validation() const noexcept {
  return errors.empty() && has_build_properties && release.major >= 8 &&
         release.major <= 18 && release.api_level.has_value() &&
         architecture == CpuArchitecture::kArm64 &&
         has_framework_vintf_metadata;
}

GsiImageAnalysis GsiImageAnalyzer::analyze(
    const GsiMetadataSource& source) const {
  GsiImageAnalysis result;
  if (options_.maximum_build_prop_bytes == 0 ||
      options_.maximum_vintf_file_bytes == 0 ||
      options_.maximum_property_count == 0) {
    result.errors.emplace_back("Analyzer limits must be non-zero");
    return result;
  }

  std::string read_error;
  std::string build_prop_path;
  auto build_prop = read_first(
      source, {"/system/build.prop", "/build.prop",
               "/system/system/build.prop"},
      options_.maximum_build_prop_bytes, read_error, build_prop_path);
  if (!build_prop.has_value()) {
    result.errors.emplace_back(
        read_error.empty() ? "Android build.prop was not found" : read_error);
    return result;
  }

  std::map<std::string, std::string> properties;
  std::string parse_error;
  if (!parse_properties(*build_prop, options_.maximum_property_count,
                        properties, parse_error)) {
    result.errors.push_back(std::move(parse_error));
    return result;
  }
  result.has_build_properties = true;
  add_evidence(result, ImageEvidenceKind::kBuildProperties, build_prop_path,
               "Parsed bounded Android system build properties");

  const auto release = property(properties, "ro.build.version.release")
                           .value_or("");
  const auto codename = property(properties, "ro.build.version.codename")
                            .value_or("");
  const auto fingerprint =
      property(properties, "ro.build.fingerprint")
          .value_or(property(properties, "ro.system.build.fingerprint")
                        .value_or(""));
  const auto sdk = property(properties, "ro.build.version.sdk");
  if (release.empty()) {
    result.errors.emplace_back("ro.build.version.release is missing");
  } else {
    const std::size_t dot = release.find('.');
    const std::string_view major_text(release.data(),
        dot == std::string::npos ? release.size() : dot);
    std::uint32_t major = 0;
    if (!parse_unsigned(major_text, major) || major > 255) {
      result.errors.emplace_back("Android release property is not numeric");
    } else {
      result.release.major = static_cast<std::uint8_t>(major);
      result.release.codename = codename;
      add_evidence(result, ImageEvidenceKind::kAndroidRelease, build_prop_path,
                   "ro.build.version.release=" + release);
    }
  }

  if (!sdk.has_value()) {
    result.errors.emplace_back("ro.build.version.sdk is missing");
  } else {
    std::uint32_t api = 0;
    if (!parse_unsigned(*sdk, api) || api == 0) {
      result.errors.emplace_back("ro.build.version.sdk is invalid");
    } else {
      result.release.api_level = api;
      add_evidence(result, ImageEvidenceKind::kApiLevel, build_prop_path,
                   "ro.build.version.sdk=" + *sdk);
    }
  }

  if (!fingerprint.empty()) {
    result.build_fingerprint = fingerprint;
    result.release.build_fingerprint = fingerprint;
    add_evidence(result, ImageEvidenceKind::kBuildFingerprint, build_prop_path,
                 fingerprint);
  } else {
    result.warnings.emplace_back("Build fingerprint is unavailable");
  }

  const std::string abilist =
      property(properties, "ro.product.cpu.abilist").value_or("");
  const std::string abi = property(properties, "ro.product.cpu.abi")
                              .value_or("");
  if (contains_abi(abilist, "arm64-v8a") || abi == "arm64-v8a") {
    result.architecture = CpuArchitecture::kArm64;
    add_evidence(result, ImageEvidenceKind::kArm64Abi, build_prop_path,
                 "Android ABI properties advertise arm64-v8a");
  } else if (abi == "armeabi-v7a" ||
             contains_abi(abilist, "armeabi-v7a")) {
    result.architecture = CpuArchitecture::kArm32;
    result.errors.emplace_back("The system image advertises ARM32 rather than ARM64");
  } else {
    result.errors.emplace_back("ARM64 ABI evidence is missing");
  }

  const auto treble = property(properties, "ro.treble.enabled");
  result.treble_enabled = treble == std::optional<std::string>("true");
  if (result.treble_enabled) {
    add_evidence(result, ImageEvidenceKind::kTrebleEnabled, build_prop_path,
                 "ro.treble.enabled=true");
  } else {
    result.warnings.emplace_back("Treble enablement is not confirmed by build.prop");
  }

  std::string manifest_path;
  std::string manifest_error;
  auto manifest = read_first(
      source, {"/system/etc/vintf/manifest.xml",
               "/system/system/etc/vintf/manifest.xml"},
      options_.maximum_vintf_file_bytes, manifest_error, manifest_path);
  const bool valid_manifest =
      manifest.has_value() && has_xml_root(*manifest, "manifest");
  if (valid_manifest) {
    add_evidence(result, ImageEvidenceKind::kFrameworkVintfManifest,
                 manifest_path, "Framework VINTF manifest XML root verified");
  }

  std::string matrix_path;
  std::string matrix_error;
  auto matrix = read_first(
      source, {"/system/etc/vintf/compatibility_matrix.xml",
               "/system/system/etc/vintf/compatibility_matrix.xml"},
      options_.maximum_vintf_file_bytes, matrix_error, matrix_path);
  const bool valid_matrix =
      matrix.has_value() && has_xml_root(*matrix, "compatibility-matrix");
  if (valid_matrix) {
    add_evidence(result, ImageEvidenceKind::kFrameworkVintfMatrix,
                 matrix_path, "Framework VINTF compatibility matrix XML root verified");
  }
  result.has_framework_vintf_metadata = valid_manifest || valid_matrix;
  if (!result.has_framework_vintf_metadata) {
    result.errors.emplace_back(
        "Framework VINTF manifest or compatibility matrix is missing or malformed");
  }

  result.gsi_compatibility_indicated =
      result.treble_enabled && result.has_framework_vintf_metadata;
  if (!result.gsi_compatibility_indicated) {
    result.warnings.emplace_back(
        "GSI compatibility is not established; Treble and framework VINTF evidence are both required");
  }
  return result;
}

}  // namespace zerodroid::gsi
