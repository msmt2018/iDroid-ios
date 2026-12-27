// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerodroid/gsi/vintf_metadata_validator.h"

#include <cassert>
#include <string>

namespace {

using zerodroid::gsi::VintfDocumentKind;
using zerodroid::gsi::VintfMetadataValidator;

void test_accepts_manifest_with_comments_and_nested_elements() {
  const std::string xml =
      "<?xml version=\"1.0\"?>\n"
      "<!-- framework manifest -->\n"
      "<manifest version=\"1.0\">"
      "<hal format=\"hidl\"><name>android.hardware.foo</name></hal>"
      "</manifest>";
  const auto result =
      VintfMetadataValidator().validate(xml, VintfDocumentKind::kManifest);
  assert(result.valid);
  assert(result.root_name == "manifest");
  assert(result.element_count == 3);
}

void test_accepts_compatibility_matrix() {
  const auto result = VintfMetadataValidator().validate(
      "<compatibility-matrix version=\"1.0\"></compatibility-matrix>",
      VintfDocumentKind::kCompatibilityMatrix);
  assert(result.valid);
}

void test_rejects_mismatched_tags() {
  const auto result = VintfMetadataValidator().validate(
      "<manifest><hal></manifest></hal>", VintfDocumentKind::kManifest);
  assert(!result.valid);
}

void test_rejects_duplicate_attributes() {
  const auto result = VintfMetadataValidator().validate(
      "<manifest version=\"1.0\" version=\"2.0\"/>",
      VintfDocumentKind::kManifest);
  assert(!result.valid);
}

void test_rejects_unknown_entities_and_dtd() {
  const auto entity = VintfMetadataValidator().validate(
      "<manifest>&external;</manifest>", VintfDocumentKind::kManifest);
  const auto dtd = VintfMetadataValidator().validate(
      "<!DOCTYPE manifest><manifest/>", VintfDocumentKind::kManifest);
  assert(!entity.valid);
  assert(!dtd.valid);
}

void test_rejects_multiple_roots_and_wrong_root() {
  const auto multiple = VintfMetadataValidator().validate(
      "<manifest/><manifest/>", VintfDocumentKind::kManifest);
  const auto wrong = VintfMetadataValidator().validate(
      "<compatibility-matrix/>", VintfDocumentKind::kManifest);
  assert(!multiple.valid);
  assert(!wrong.valid);
}

void test_rejects_adjacent_attributes_without_whitespace() {
  const auto result = VintfMetadataValidator().validate(
      "<manifest a=\"1\"b=\"2\"/>", VintfDocumentKind::kManifest);
  assert(!result.valid);
}

void test_enforces_depth_and_byte_limits() {
  zerodroid::gsi::VintfXmlLimits limits;
  limits.maximum_depth = 2;
  const auto deep = VintfMetadataValidator(limits).validate(
      "<manifest><a><b/></a></manifest>", VintfDocumentKind::kManifest);
  limits.maximum_depth = 64;
  limits.maximum_bytes = 8;
  const auto large = VintfMetadataValidator(limits).validate(
      "<manifest/>", VintfDocumentKind::kManifest);
  assert(!deep.valid);
  assert(!large.valid);
}

}  // namespace

int main() {
  test_accepts_manifest_with_comments_and_nested_elements();
  test_accepts_compatibility_matrix();
  test_rejects_mismatched_tags();
  test_rejects_duplicate_attributes();
  test_rejects_unknown_entities_and_dtd();
  test_rejects_multiple_roots_and_wrong_root();
  test_rejects_adjacent_attributes_without_whitespace();
  test_enforces_depth_and_byte_limits();
  return 0;
}
