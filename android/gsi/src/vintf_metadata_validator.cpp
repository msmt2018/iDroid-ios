// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/vintf_metadata_validator.h"

#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zerodroid::gsi {
namespace {

bool is_name_start(char value) noexcept {
  const unsigned char ch = static_cast<unsigned char>(value);
  return std::isalpha(ch) != 0 || value == '_' || value == ':';
}

bool is_name_char(char value) noexcept {
  const unsigned char ch = static_cast<unsigned char>(value);
  return is_name_start(value) || std::isdigit(ch) != 0 || value == '-' ||
         value == '.';
}

bool is_space(char value) noexcept {
  return std::isspace(static_cast<unsigned char>(value)) != 0;
}

bool is_numeric_entity(std::string_view entity) noexcept {
  if (entity.size() < 2 || entity.front() != '#') return false;
  std::size_t cursor = 1;
  int base = 10;
  if (cursor < entity.size() &&
      (entity[cursor] == 'x' || entity[cursor] == 'X')) {
    ++cursor;
    base = 16;
  }
  if (cursor == entity.size()) return false;
  for (; cursor < entity.size(); ++cursor) {
    const unsigned char ch = static_cast<unsigned char>(entity[cursor]);
    if (base == 10 ? std::isdigit(ch) == 0 : std::isxdigit(ch) == 0) {
      return false;
    }
  }
  return true;
}

class XmlValidator final {
 public:
  XmlValidator(std::string_view input, VintfDocumentKind kind,
               const VintfXmlLimits& limits)
      : input_(input), expected_kind_(kind), limits_(limits) {}

  VintfXmlValidation run() {
    if (limits_.maximum_bytes == 0 || limits_.maximum_elements == 0 ||
        limits_.maximum_depth == 0 ||
        limits_.maximum_attributes_per_element == 0) {
      return failure("XML parser limits must be non-zero");
    }
    if (input_.size() > limits_.maximum_bytes) {
      return failure("VINTF XML exceeds configured byte limit");
    }
    if (input_.find('\0') != std::string_view::npos) {
      return failure("VINTF XML contains a NUL byte");
    }

    while (position_ < input_.size()) {
      if (input_[position_] != '<') {
        if (!parse_text()) return failure(error_);
      } else if (starts_with("<!--")) {
        if (!parse_comment()) return failure(error_);
      } else if (starts_with("<?")) {
        if (!parse_processing_instruction()) return failure(error_);
      } else if (starts_with("<![CDATA[")) {
        if (!parse_cdata()) return failure(error_);
      } else if (starts_with("<!")) {
        return failure("DTD, entity declarations, and XML declarations are forbidden");
      } else if (starts_with("</")) {
        if (!parse_end_element()) return failure(error_);
      } else if (!parse_start_element()) {
        return failure(error_);
      }
    }

    if (!stack_.empty()) return failure("Unclosed XML element: " + stack_.back());
    if (!seen_root_) return failure("VINTF XML has no document element");
    if (!closed_root_) return failure("VINTF XML root element is incomplete");

    VintfXmlValidation result;
    result.valid = true;
    result.element_count = element_count_;
    result.root_name = root_name_;
    return result;
  }

 private:
  bool starts_with(std::string_view token) const noexcept {
    return input_.substr(position_).starts_with(token);
  }

  VintfXmlValidation failure(std::string message) const {
    VintfXmlValidation result;
    result.element_count = element_count_;
    result.root_name = root_name_;
    result.error = std::move(message);
    return result;
  }

  void skip_space() noexcept {
    while (position_ < input_.size() && is_space(input_[position_])) ++position_;
  }

  bool parse_name(std::string& name) {
    if (position_ >= input_.size() || !is_name_start(input_[position_])) {
      error_ = "Expected XML name";
      return false;
    }
    const std::size_t begin = position_++;
    while (position_ < input_.size() && is_name_char(input_[position_])) ++position_;
    name.assign(input_.substr(begin, position_ - begin));
    return true;
  }

  bool validate_entities(std::string_view value) {
    std::size_t cursor = 0;
    while (cursor < value.size()) {
      if (value[cursor] != '&') {
        if (value[cursor] == '<') {
          error_ = "Unescaped '<' in XML text or attribute";
          return false;
        }
        ++cursor;
        continue;
      }
      const std::size_t semicolon = value.find(';', cursor + 1);
      if (semicolon == std::string_view::npos) {
        error_ = "Unterminated XML entity reference";
        return false;
      }
      const std::string_view entity =
          value.substr(cursor + 1, semicolon - cursor - 1);
      if (entity.empty() ||
          (entity != "amp" && entity != "lt" && entity != "gt" &&
           entity != "apos" && entity != "quot" &&
           !is_numeric_entity(entity))) {
        error_ = "Unknown or invalid XML entity reference";
        return false;
      }
      cursor = semicolon + 1;
    }
    return true;
  }

  bool parse_text() {
    const std::size_t begin = position_;
    const std::size_t end = input_.find('<', position_);
    position_ = end == std::string_view::npos ? input_.size() : end;
    const std::string_view text = input_.substr(begin, position_ - begin);
    if (text.find("]]>") != std::string_view::npos) {
      error_ = "The sequence ]]> is forbidden in XML character data";
      return false;
    }
    if (!validate_entities(text)) return false;
    if (stack_.empty()) {
      for (char ch : text) {
        if (!is_space(ch)) {
          error_ = "Non-whitespace text outside the document element";
          return false;
        }
      }
    }
    return true;
  }

  bool parse_comment() {
    const std::size_t end = input_.find("-->", position_ + 4);
    if (end == std::string_view::npos) {
      error_ = "Unterminated XML comment";
      return false;
    }
    if (input_.substr(position_ + 4, end - position_ - 4).find("--") !=
        std::string_view::npos) {
      error_ = "XML comment contains forbidden '--'";
      return false;
    }
    position_ = end + 3;
    return true;
  }

  bool parse_processing_instruction() {
    const std::size_t end = input_.find("?>", position_ + 2);
    if (end == std::string_view::npos) {
      error_ = "Unterminated XML processing instruction";
      return false;
    }
    const std::string_view body =
        input_.substr(position_ + 2, end - position_ - 2);
    if (body.empty() || !is_name_start(body.front())) {
      error_ = "Malformed XML processing instruction";
      return false;
    }
    if (body.starts_with("xml") && (seen_root_ || position_ != 0)) {
      error_ = "XML declaration is only permitted at the beginning";
      return false;
    }
    position_ = end + 2;
    return true;
  }

  bool parse_cdata() {
    if (stack_.empty()) {
      error_ = "CDATA is not permitted outside the document element";
      return false;
    }
    const std::size_t end = input_.find("]]>", position_ + 9);
    if (end == std::string_view::npos) {
      error_ = "Unterminated XML CDATA section";
      return false;
    }
    position_ = end + 3;
    return true;
  }

  bool parse_start_element() {
    ++position_;
    std::string name;
    if (!parse_name(name)) return false;
    if (closed_root_) {
      error_ = "Multiple document elements are not permitted";
      return false;
    }
    if (!seen_root_) {
      const std::string_view expected =
          expected_kind_ == VintfDocumentKind::kManifest
              ? "manifest"
              : "compatibility-matrix";
      if (name != expected) {
        error_ = "Unexpected VINTF document root: " + name;
        return false;
      }
      root_name_ = name;
      seen_root_ = true;
    }
    if (element_count_ >= limits_.maximum_elements) {
      error_ = "VINTF XML exceeds configured element-count limit";
      return false;
    }
    ++element_count_;

    std::vector<std::string> attributes;
    bool self_closing = false;
    bool terminated = false;
    while (position_ < input_.size()) {
      skip_space();
      if (starts_with("/>")) {
        position_ += 2;
        self_closing = true;
        terminated = true;
        break;
      }
      if (input_[position_] == '>') {
        ++position_;
        terminated = true;
        break;
      }
      if (attributes.size() >= limits_.maximum_attributes_per_element) {
        error_ = "XML element exceeds configured attribute-count limit";
        return false;
      }
      std::string attribute;
      if (!parse_name(attribute)) return false;
      for (const std::string& existing : attributes) {
        if (existing == attribute) {
          error_ = "Duplicate XML attribute: " + attribute;
          return false;
        }
      }
      attributes.push_back(attribute);
      skip_space();
      if (position_ >= input_.size() || input_[position_] != '=') {
        error_ = "XML attribute is missing '='";
        return false;
      }
      ++position_;
      skip_space();
      if (position_ >= input_.size() ||
          (input_[position_] != '"' && input_[position_] != '\'')) {
        error_ = "XML attribute value must be quoted";
        return false;
      }
      const char quote = input_[position_++];
      const std::size_t value_begin = position_;
      while (position_ < input_.size() && input_[position_] != quote) {
        if (input_[position_] == '<') {
          error_ = "'<' is forbidden in XML attribute values";
          return false;
        }
        ++position_;
      }
      if (position_ >= input_.size()) {
        error_ = "Unterminated XML attribute value";
        return false;
      }
      if (!validate_entities(input_.substr(value_begin, position_ - value_begin))) {
        return false;
      }
      ++position_;
      if (position_ < input_.size() && input_[position_] != '/' &&
          input_[position_] != '>' && !is_space(input_[position_])) {
        error_ = "XML attributes must be separated by whitespace";
        return false;
      }
    }
    if (!terminated) {
      error_ = "Unterminated XML start element";
      return false;
    }

    if (stack_.size() >= limits_.maximum_depth) {
      error_ = "VINTF XML exceeds configured nesting-depth limit";
      return false;
    }
    if (!self_closing) {
      stack_.push_back(std::move(name));
    } else if (stack_.empty()) {
      closed_root_ = true;
    }
    return true;
  }

  bool parse_end_element() {
    position_ += 2;
    std::string name;
    if (!parse_name(name)) return false;
    skip_space();
    if (position_ >= input_.size() || input_[position_] != '>') {
      error_ = "Malformed XML end element";
      return false;
    }
    ++position_;
    if (stack_.empty() || stack_.back() != name) {
      error_ = "Mismatched XML end element: " + name;
      return false;
    }
    stack_.pop_back();
    if (stack_.empty()) closed_root_ = true;
    return true;
  }

  std::string_view input_;
  VintfDocumentKind expected_kind_;
  const VintfXmlLimits& limits_;
  std::size_t position_ = 0;
  std::size_t element_count_ = 0;
  std::vector<std::string> stack_;
  std::string root_name_;
  std::string error_;
  bool seen_root_ = false;
  bool closed_root_ = false;
};

}  // namespace

VintfXmlValidation VintfMetadataValidator::validate(
    std::string_view document, VintfDocumentKind expected_kind) const {
  return XmlValidator(document, expected_kind, limits_).run();
}

}  // namespace zerodroid::gsi
