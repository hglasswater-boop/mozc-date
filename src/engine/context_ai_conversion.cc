#include "engine/context_ai_conversion.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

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

// Only a kanji spelling can earn the one extra live slot. The reading
// has already passed the all-hiragana check. Compare whole code points.
size_t MatchingEnding(absl::string_view word, absl::string_view reading) {
  if (!Util::ContainsScriptType(word, Util::KANJI)) return 0;
  size_t length = 0;
  char32_t a, b;
  while (Util::SplitLastChar32(word, &word, &a) &&
         Util::SplitLastChar32(reading, &reading, &b) && a == b) {
    ++length;
  }
  return length;
}

bool IsProtected(const Candidate& c, bool earlier_segment, bool first_choice) {
  constexpr uint32_t kPersonalized =
      Attribute::USER_DICTIONARY | Attribute::USER_HISTORY_PREDICTION |
      Attribute::USER_SEGMENT_HISTORY_REWRITER;
  constexpr uint32_t kAlwaysProtected =
      Attribute::NO_MODIFICATION | Attribute::COMMAND_CANDIDATE |
      Attribute::RERANKED;
  constexpr uint32_t kDateFlags =
      Attribute::NO_LEARNING | Attribute::NO_VARIANTS_EXPANSION;
  // Earlier segments are never scored or moved. Their personalized
  // alternatives cannot veto an unrelated target. An automatically learned
  // first choice can provide context while remaining frozen. Explicit first
  // choices, special protections and every protected target stay protected.
  uint32_t protected_attributes = kAlwaysProtected | kPersonalized;
  if (earlier_segment) {
    protected_attributes &= ~(first_choice
                                  ? Attribute::USER_SEGMENT_HISTORY_REWRITER
                                  : kPersonalized);
  }
  return (c.attributes & protected_attributes) ||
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
    const bool earlier = i < input.target_segment;
    for (size_t j = 0; j < segment.candidates_size(); ++j) {
      if (IsProtected(segment.candidate(j), earlier, j == 0)) {
        return std::nullopt;
      }
    }
    if (earlier) {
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

std::optional<ContextAiConversion> BuildLiveContextAiConversion(
    const converter::Segments& segments, absl::string_view committed_left) {
  auto input = BuildContextAiConversion(segments, committed_left);
  constexpr size_t kHead = 3;
  if (!input || input->words.size() <= kHead) return input;

  // Preserve Mozc's first three. If one is just the reading, allow a
  // kanji alternative; otherwise require a longer shared ending (e.g.
  // 書くが vs 核が). Break ties in Mozc order, never by a word list.
  size_t longest = 0;
  bool has_reading = false;
  for (size_t i = 0; i < kHead; ++i) {
    has_reading |= input->words[i] == input->reading;
    longest = std::max(longest, MatchingEnding(input->words[i], input->reading));
  }
  if (has_reading) longest = 0;
  size_t chosen = input->words.size();
  for (size_t i = kHead; i < input->words.size(); ++i) {
    const auto& word = input->words[i];
    const size_t length = MatchingEnding(word, input->reading);
    if (length > longest &&
        std::find(input->words.begin(), input->words.begin() + kHead, word) ==
            input->words.begin() + kHead) {
      chosen = i;
      longest = length;
    }
  }
  const bool extra = chosen < input->words.size();
  if (extra && chosen != kHead) {
    input->words[kHead] = std::move(input->words[chosen]);
    input->indices[kHead] = input->indices[chosen];
  }
  input->words.resize(kHead + extra);
  input->indices.resize(kHead + extra);
  return input;
}

}  // namespace mozc::engine
