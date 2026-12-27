// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/vintf_model_parser.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace zerodroid::gsi {
namespace {

struct XmlNode {
  std::string name;
  std::map<std::string, std::string> attributes;
  std::string text;
  std::vector<XmlNode> children;
};

bool is_space(const char value) noexcept {
  return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

std::string_view trim(std::string_view value) noexcept {
  while (!value.empty() && is_space(value.front())) value.remove_prefix(1);
  while (!value.empty() && is_space(value.back())) value.remove_suffix(1);
  return value;
}

bool name_start(const char value) noexcept {
  return (value >= 'A' && value <= 'Z') ||
         (value >= 'a' && value <= 'z') || value == '_' || value == ':';
}

bool name_char(const char value) noexcept {
  return name_start(value) || (value >= '0' && value <= '9') ||
         value == '-' || value == '.';
}

bool append_codepoint(std::string& output, std::uint32_t value) {
  if (value == 0 || value > 0x7fU) return false;
  output.push_back(static_cast<char>(value));
  return true;
}

bool decode_entities(std::string_view input, std::string& output) {
  output.clear();
  for (std::size_t i = 0; i < input.size();) {
    if (input[i] != '&') {
      output.push_back(input[i++]);
      continue;
    }
    const std::size_t end = input.find(';', i + 1);
    if (end == std::string_view::npos) return false;
    const auto entity = input.substr(i + 1, end - i - 1);
    if (entity == "amp") output.push_back('&');
    else if (entity == "lt") output.push_back('<');
    else if (entity == "gt") output.push_back('>');
    else if (entity == "apos") output.push_back('\'');
    else if (entity == "quot") output.push_back('"');
    else if (!entity.empty() && entity.front() == '#') {
      std::uint32_t codepoint = 0;
      int base = 10;
      auto digits = entity.substr(1);
      if (!digits.empty() && (digits.front() == 'x' || digits.front() == 'X')) {
        base = 16;
        digits.remove_prefix(1);
      }
      if (digits.empty()) return false;
      const auto parsed = std::from_chars(
          digits.data(), digits.data() + digits.size(), codepoint, base);
      if (parsed.ec != std::errc{} ||
          parsed.ptr != digits.data() + digits.size() ||
          !append_codepoint(output, codepoint)) return false;
    } else {
      return false;
    }
    i = end + 1;
  }
  return true;
}

class BoundedXmlTreeParser final {
 public:
  BoundedXmlTreeParser(std::string_view xml, const VintfModelParserLimits& limits)
      : xml_(xml), limits_(limits) {}

  bool parse(XmlNode& root, std::string& error) {
    if (!VintfMetadataValidator(limits_.xml)
             .validate(xml_, VintfDocumentKind::kManifest).valid &&
        !VintfMetadataValidator(limits_.xml)
             .validate(xml_, VintfDocumentKind::kCompatibilityMatrix).valid) {
      error = "XML failed bounded VINTF structural validation";
      return false;
    }

    std::vector<XmlNode*> stack;
    bool root_seen = false;
    while (position_ < xml_.size()) {
      if (xml_[position_] != '<') {
        const auto end = xml_.find('<', position_);
        const auto stop = end == std::string_view::npos ? xml_.size() : end;
        std::string decoded;
        if (!decode_entities(xml_.substr(position_, stop - position_), decoded)) {
          error = "Invalid XML entity in element text";
          return false;
        }
        if (!stack.empty()) {
          if (decoded.size() > limits_.maximum_text_bytes -
                                   std::min(limits_.maximum_text_bytes,
                                            stack.back()->text.size())) {
            error = "VINTF element text exceeds configured limit";
            return false;
          }
          stack.back()->text += decoded;
        } else if (!trim(decoded).empty()) {
          error = "Non-whitespace text outside VINTF root";
          return false;
        }
        position_ = stop;
        continue;
      }
      if (starts("<!--")) {
        const auto end = xml_.find("-->", position_ + 4);
        if (end == std::string_view::npos) {
          error = "Unterminated XML comment";
          return false;
        }
        position_ = end + 3;
        continue;
      }
      if (starts("<?")) {
        const auto end = xml_.find("?>", position_ + 2);
        if (end == std::string_view::npos) {
          error = "Unterminated XML processing instruction";
          return false;
        }
        position_ = end + 2;
        continue;
      }
      if (starts("<![CDATA[")) {
        const auto end = xml_.find("]]>", position_ + 9);
        if (end == std::string_view::npos || stack.empty()) {
          error = "Invalid or unterminated CDATA section";
          return false;
        }
        const auto value = xml_.substr(position_ + 9, end - position_ - 9);
        if (value.size() > limits_.maximum_text_bytes -
                               std::min(limits_.maximum_text_bytes,
                                        stack.back()->text.size())) {
          error = "CDATA text exceeds configured limit";
          return false;
        }
        stack.back()->text.append(value);
        position_ = end + 3;
        continue;
      }
      if (starts("</")) {
        position_ += 2;
        std::string closing;
        if (!read_name(closing) || stack.empty() ||
            stack.back()->name != closing) {
          error = "Mismatched VINTF XML closing element";
          return false;
        }
        skip_space();
        if (!consume('>')) {
          error = "Malformed VINTF XML closing element";
          return false;
        }
        stack.pop_back();
        continue;
      }
      if (starts("<!")) {
        error = "DTD and declarations are not supported";
        return false;
      }

      ++position_;
      XmlNode node;
      if (!read_name(node.name)) {
        error = "Invalid VINTF XML element name";
        return false;
      }
      bool self_closing = false;
      while (true) {
        skip_space();
        if (consume('>')) break;
        if (consume('/')) {
          if (!consume('>')) {
            error = "Malformed self-closing VINTF element";
            return false;
          }
          self_closing = true;
          break;
        }
        std::string key;
        if (!read_name(key)) {
          error = "Invalid VINTF XML attribute name";
          return false;
        }
        skip_space();
        if (!consume('=')) {
          error = "VINTF XML attribute has no value";
          return false;
        }
        skip_space();
        if (position_ >= xml_.size() ||
            (xml_[position_] != '"' && xml_[position_] != '\'')) {
          error = "VINTF XML attribute value is not quoted";
          return false;
        }
        const char quote = xml_[position_++];
        const auto end = xml_.find(quote, position_);
        if (end == std::string_view::npos) {
          error = "Unterminated VINTF XML attribute";
          return false;
        }
        std::string value;
        if (!decode_entities(xml_.substr(position_, end - position_), value) ||
            value.size() > limits_.maximum_text_bytes ||
            !node.attributes.emplace(std::move(key), std::move(value)).second) {
          error = "Invalid, oversized, or duplicate VINTF XML attribute";
          return false;
        }
        position_ = end + 1;
      }

      if (!root_seen) {
        root = std::move(node);
        root_seen = true;
        if (!self_closing) stack.push_back(&root);
      } else {
        if (stack.empty()) {
          error = "Multiple VINTF XML document elements";
          return false;
        }
        stack.back()->children.push_back(std::move(node));
        XmlNode* inserted = &stack.back()->children.back();
        if (!self_closing) stack.push_back(inserted);
      }
      if (stack.size() > limits_.xml.maximum_depth) {
        error = "VINTF XML nesting depth exceeds configured limit";
        return false;
      }
      if (++element_count_ > limits_.xml.maximum_elements) {
        error = "VINTF XML element count exceeds configured limit";
        return false;
      }
    }
    if (!root_seen || !stack.empty()) {
      error = "VINTF XML document is incomplete";
      return false;
    }
    return true;
  }

 private:
  bool starts(std::string_view token) const noexcept {
    return xml_.substr(position_).starts_with(token);
  }

  void skip_space() noexcept {
    while (position_ < xml_.size() && is_space(xml_[position_])) ++position_;
  }

  bool consume(const char expected) noexcept {
    if (position_ >= xml_.size() || xml_[position_] != expected) return false;
    ++position_;
    return true;
  }

  bool read_name(std::string& name) {
    if (position_ >= xml_.size() || !name_start(xml_[position_])) return false;
    const std::size_t begin = position_++;
    while (position_ < xml_.size() && name_char(xml_[position_])) ++position_;
    name.assign(xml_.substr(begin, position_ - begin));
    return true;
  }

  std::string_view xml_;
  const VintfModelParserLimits& limits_;
  std::size_t position_ = 0;
  std::size_t element_count_ = 0;
};

const XmlNode* child(const XmlNode& node, std::string_view name) {
  const auto found = std::find_if(
      node.children.begin(), node.children.end(),
      [name](const XmlNode& item) { return item.name == name; });
  return found == node.children.end() ? nullptr : &*found;
}

std::vector<const XmlNode*> children(const XmlNode& node,
                                     std::string_view name) {
  std::vector<const XmlNode*> result;
  for (const auto& item : node.children) {
    if (item.name == name) result.push_back(&item);
  }
  return result;
}

bool scalar(const XmlNode& node, std::string_view name,
            std::string& value, bool required, std::string& error) {
  const auto* item = child(node, name);
  if (item == nullptr) {
    if (required) error = "Missing required <" + std::string(name) + "> element";
    return !required;
  }
  if (!item->children.empty() || trim(item->text).empty()) {
    error = "Expected scalar text in <" + std::string(name) + ">";
    return false;
  }
  value.assign(trim(item->text));
  return true;
}

bool parse_unsigned(std::string_view text, unsigned int& value) {
  if (text.empty()) return false;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

bool parse_version(std::string_view text, bool aidl, VintfVersion& version) {
  const auto dot = text.find('.');
  if (aidl) {
    if (dot != std::string_view::npos || text.find('-') != std::string_view::npos)
      return false;
    return parse_unsigned(text, version.major) &&
           (version.minor = 0U, version.major > 0U);
  }
  if (dot == std::string_view::npos ||
      text.find('-', dot) != std::string_view::npos) return false;
  return parse_unsigned(text.substr(0, dot), version.major) &&
         parse_unsigned(text.substr(dot + 1), version.minor) &&
         version.major > 0U;
}

bool parse_optional(const XmlNode& hal, bool& optional, std::string& error) {
  const auto found = hal.attributes.find("optional");
  if (found == hal.attributes.end()) {
    optional = false;
    return true;
  }
  if (found->second == "true") optional = true;
  else if (found->second == "false") optional = false;
  else {
    error = "HAL optional attribute must be true or false";
    return false;
  }
  return true;
}

bool parse_hal(const XmlNode& node, bool matrix,
               const VintfModelParserLimits& limits,
               VintfHalDeclaration& output, std::string& error) {
  output.format = "hidl";
  const auto format = node.attributes.find("format");
  if (format != node.attributes.end()) output.format = format->second;
  if (output.format != "hidl" && output.format != "aidl" &&
      output.format != "native") {
    error = "Unsupported VINTF HAL format: " + output.format;
    return false;
  }
  if (!parse_optional(node, output.optional, error)) return false;
  if (!scalar(node, "name", output.name, true, error)) return false;

  const auto version_nodes = children(node, "version");
  if (version_nodes.size() > limits.maximum_versions_per_hal) {
    error = "HAL version count exceeds configured limit";
    return false;
  }
  for (const XmlNode* version_node : version_nodes) {
    if (!version_node->children.empty()) {
      error = "HAL version element must contain scalar text";
      return false;
    }
    VintfVersion version;
    if (!parse_version(trim(version_node->text), output.format == "aidl",
                       version)) {
      error = "Unsupported or malformed HAL version; ranges are not accepted";
      return false;
    }
    output.versions.push_back(version);
  }
  if (output.format == "native" && !output.versions.empty()) {
    error = "Native HAL versions are not represented by this compatibility model";
    return false;
  }
  if (output.format != "native" && output.versions.empty()) {
    error = "HIDL/AIDL HAL declaration has no version";
    return false;
  }

  for (const auto& item : node.children) {
    if (item.name != "name" && item.name != "version" &&
        item.name != "interface" && item.name != "transport") {
      error = "Unsupported HAL child element: " + item.name;
      return false;
    }
  }

  const auto interface_nodes = children(node, "interface");
  if (interface_nodes.size() > limits.maximum_interfaces_per_hal) {
    error = "HAL interface count exceeds configured limit";
    return false;
  }
  for (const XmlNode* interface_node : interface_nodes) {
    for (const auto& item : interface_node->children) {
      if (item.name != "name" && item.name != "instance") {
        error = "Unsupported HAL interface element: " + item.name;
        return false;
      }
    }
    VintfInterfaceInstance interface;
    if (!scalar(*interface_node, "name", interface.name, true, error))
      return false;
    const auto instance_nodes = children(*interface_node, "instance");
    if (instance_nodes.size() > limits.maximum_instances_per_interface) {
      error = "HAL instance count exceeds configured limit";
      return false;
    }
    for (const XmlNode* instance_node : instance_nodes) {
      if (!instance_node->children.empty() ||
          trim(instance_node->text).empty()) {
        error = "HAL instance must contain scalar text";
        return false;
      }
      interface.instances.emplace_back(trim(instance_node->text));
    }
    if (interface.instances.empty()) {
      error = "HAL interface has no concrete <instance>; regex instances are unsupported";
      return false;
    }
    output.interfaces.push_back(std::move(interface));
  }
  if (!matrix && output.optional) {
    error = "Device manifest HAL optional attribute is not accepted by this model";
    return false;
  }
  return true;
}

bool parse_root(const XmlNode& root, std::string_view expected_name,
                std::string_view expected_type, std::string& error) {
  if (root.name != expected_name) {
    error = "Unexpected VINTF root element: " + root.name;
    return false;
  }
  const auto type = root.attributes.find("type");
  if (type == root.attributes.end() || type->second != expected_type) {
    error = "VINTF root type does not match expected " +
            std::string(expected_type);
    return false;
  }
  const auto version = root.attributes.find("version");
  if (version == root.attributes.end() || version->second.empty()) {
    error = "VINTF root meta-version is missing";
    return false;
  }
  const auto dot = version->second.find('.');
  unsigned int major = 0;
  unsigned int minor = 0;
  if (dot == std::string::npos ||
      !parse_unsigned(std::string_view(version->second).substr(0, dot), major) ||
      !parse_unsigned(std::string_view(version->second).substr(dot + 1), minor) ||
      major == 0U) {
    error = "VINTF root meta-version is malformed";
    return false;
  }
  return true;
}

}  // namespace

VintfDeviceManifestParseResult VintfModelParser::parse_device_manifest(
    const std::string_view xml) const {
  VintfDeviceManifestParseResult result;
  XmlNode root;
  if (!BoundedXmlTreeParser(xml, limits_).parse(root, result.error)) return result;
  if (!parse_root(root, "manifest", "device", result.error)) return result;

  const auto hal_nodes = children(root, "hal");
  if (hal_nodes.size() > limits_.maximum_hals) {
    result.error = "Device manifest HAL count exceeds configured limit";
    return result;
  }
  for (const XmlNode* node : hal_nodes) {
    VintfHalDeclaration declaration;
    if (!parse_hal(*node, false, limits_, declaration, result.error))
      return result;
    if (declaration.format == "aidl") {
      const auto meta = root.attributes.find("version");
      unsigned int meta_major = 0;
      const auto dot = meta == root.attributes.end()
                           ? std::string::npos
                           : meta->second.find('.');
      if (meta == root.attributes.end() || dot == std::string::npos ||
          !parse_unsigned(std::string_view(meta->second).substr(0, dot),
                          meta_major) ||
          meta_major < 2U) {
        result.error = "AIDL HAL requires VINTF manifest meta-version 2.0 or newer";
        return result;
      }
    }
    result.manifest.hals.push_back(std::move(declaration));
  }
  result.valid = true;
  return result;
}

VintfFrameworkMatrixParseResult VintfModelParser::parse_framework_matrix(
    const std::string_view xml) const {
  VintfFrameworkMatrixParseResult result;
  XmlNode root;
  if (!BoundedXmlTreeParser(xml, limits_).parse(root, result.error))
    return result;
  if (!parse_root(root, "compatibility-matrix", "framework", result.error))
    return result;

  const auto hal_nodes = children(root, "hal");
  if (hal_nodes.size() > limits_.maximum_hals) {
    result.error = "Framework matrix HAL count exceeds configured limit";
    return result;
  }
  for (const XmlNode* node : hal_nodes) {
    VintfHalDeclaration declaration;
    if (!parse_hal(*node, true, limits_, declaration, result.error))
      return result;
    if (declaration.format == "aidl") {
      const auto meta = root.attributes.find("version");
      unsigned int meta_major = 0;
      const auto dot = meta == root.attributes.end()
                           ? std::string::npos
                           : meta->second.find('.');
      if (meta == root.attributes.end() || dot == std::string::npos ||
          !parse_unsigned(std::string_view(meta->second).substr(0, dot),
                          meta_major) ||
          meta_major < 2U) {
        result.error = "AIDL HAL requires VINTF matrix meta-version 2.0 or newer";
        return result;
      }
    }
    result.matrix.hals.push_back(VintfFrameworkRequirement{
        std::move(declaration.name), std::move(declaration.format),
        std::move(declaration.versions), std::move(declaration.interfaces),
        declaration.optional});
  }
  result.valid = true;
  return result;
}

}  // namespace zerodroid::gsi
