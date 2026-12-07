#include "engine/context_ai_conversion.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "absl/strings/string_view.h"
#include "base/util.h"
#include "converter/attribute.h"
#include "converter/segments.h"

namespace mozc::engine {
namespace {

using converter::Attribute;
using converter::Candidate;
using converter::Segment;

constexpr size_t kMaxLeftBytes = 576;
constexpr size_t kMaxReadingBytes = 96;
constexpr size_t kMaxWordBytes = 128;
constexpr size_t kMaxSegments = 4;
constexpr size_t kMaxCandidates = 12;

bool IsProtected(const Candidate& c) {
  constexpr uint32_t kProtected =
      Attribute::USER_DICTIONARY | Attribute::USER_HISTORY_PREDICTION |
      Attribute::USER_SEGMENT_HISTORY_REWRITER | Attribute::NO_MODIFICATION |
      Attribute::COMMAND_CANDIDATE | Attribute::RERANKED;
  constexpr uint32_t kDateFlags =
      Attribute::NO_LEARNING | Attribute::NO_VARIANTS_EXPANSION;
  return (c.attributes & kProtected) ||
         (c.category == Candidate::OTHER &&
          (c.attributes & kDateFlags) == kDateFlags);
}

bool IsEligible(const Candidate& c, absl::string_view key) {
  return c.key == key && c.category == Candidate::DEFAULT_CATEGORY &&
         !(c.attributes & Attribute::PARTIALLY_KEY_CONSUMED) &&
         !c.value.empty() && c.value.size() <= kMaxWordBytes &&
         c.value.find_first_of("\t\n\r\0", 0, 4) == std::string::npos;
}

}  // namespace

std::optional<ContextAiConversion> BuildContextAiConversion(
    const converter::Segments& segments, absl::string_view committed_left,
    size_t max_candidates) {
  const size_t n = segments.conversion_segments_size();
  if (n == 0 || n > kMaxSegments || committed_left.size() > kMaxLeftBytes ||
      max_candidates < 2 || max_candidates > kMaxCandidates) {
    return std::nullopt;
  }

  ContextAiConversion input;
  input.target_segment = n - 1;
  input.left = std::string(committed_left);
  for (size_t i = 0; i < n; ++i) {
    const auto& segment = segments.conversion_segment(i);
    const auto key = segment.key();
    if (segment.segment_type() != Segment::FREE || key.empty() ||
        key.size() > kMaxReadingBytes ||
        !Util::IsScriptType(key, Util::HIRAGANA) ||
        segment.candidates_size() == 0 ||
        !IsEligible(segment.candidate(0), key)) {
      return std::nullopt;
    }
    for (size_t j = 0; j < segment.candidates_size(); ++j) {
      if (IsProtected(segment.candidate(j))) return std::nullopt;
    }
    if (i < input.target_segment) {
      // The earlier segments remain exactly as Mozc selected them. Their
      // first candidates provide context even before the user commits them.
      input.left += segment.candidate(0).value;
      if (input.left.size() > kMaxLeftBytes) return std::nullopt;
      continue;
    }
    input.reading = std::string(key);
    for (size_t j = 0; j < segment.candidates_size() &&
                       input.words.size() < max_candidates; ++j) {
      const Candidate& candidate = segment.candidate(j);
      if (!IsEligible(candidate, key)) continue;
      input.words.push_back(candidate.value);
      input.indices.push_back(static_cast<int>(j));
    }
  }
  if (input.left.empty() || input.words.size() < 2) return std::nullopt;
  return input;
}

}  // namespace mozc::engine
