// Copyright 2010-2021, Google Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "rewriter/english_word_dictionary_rewriter.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/match.h"
#include "absl/strings/string_view.h"
#include "base/util.h"
#include "composer/composer.h"
#include "converter/attribute.h"
#include "converter/candidate.h"
#include "converter/segments.h"
#include "protocol/config.pb.h"
#include "request/conversion_request.h"
#include "rewriter/rewriter_interface.h"

namespace mozc {
namespace {

constexpr size_t kMaxEnglishWordLength = 40;
constexpr size_t kMaxPrefixCandidates = 8;
constexpr size_t kMaxSpellingCandidates = 5;
constexpr uint8_t kMaxSpellingTier = 60;

struct EnglishWordData {
  const char* word;
  uint8_t tier;
};

// Generated from ESDB/SCOWL. The generated words are ASCII lower-case and
// sorted lexicographically so prefix lookup can use lower_bound.
#include "rewriter/english_word_dictionary_data.inc"
#include "rewriter/english_plural_completion_data.inc"

static_assert(std::size(kEnglishWordDictionary) == kPluralCompletionEntryCount);
static_assert(std::size(kPluralCompletionFlags) ==
              (kPluralCompletionEntryCount + 31) / 32);

struct ManualWordEntry {
  absl::string_view key;
  absl::string_view value;
  uint8_t tier;
};

// Modern product/development vocabulary and canonical capitalization that is
// useful for PC input but may lag behind a general spelling dictionary.
constexpr ManualWordEntry kManualWords[] = {
    {"android", "Android", 20},
    {"api", "API", 20},
    {"azure", "Azure", 20},
    {"bazel", "Bazel", 20},
    {"chatgpt", "ChatGPT", 20},
    {"chromium", "Chromium", 20},
    {"docker", "Docker", 20},
    {"github", "GitHub", 20},
    {"gitlab", "GitLab", 20},
    {"gmail", "Gmail", 20},
    {"google", "Google", 20},
    {"javascript", "JavaScript", 20},
    {"json", "JSON", 20},
    {"kubernetes", "Kubernetes", 20},
    {"linux", "Linux", 20},
    {"macos", "macOS", 20},
    {"markdown", "Markdown", 20},
    {"mysql", "MySQL", 20},
    {"nodejs", "Node.js", 20},
    {"npm", "npm", 20},
    {"nvidia", "NVIDIA", 20},
    {"openai", "OpenAI", 20},
    {"postgresql", "PostgreSQL", 20},
    {"powershell", "PowerShell", 20},
    {"python", "Python", 20},
    {"react", "React", 20},
    {"rust", "Rust", 20},
    {"sqlite", "SQLite", 20},
    {"typescript", "TypeScript", 20},
    {"unicode", "Unicode", 20},
    {"windows", "Windows", 20},
    {"yaml", "YAML", 20},
};

struct RankedWord {
  absl::string_view key;
  absl::string_view value;
  uint8_t tier;
  int distance;
  bool is_plural_completion = false;
};

bool IsAsciiWordInput(absl::string_view input) {
  if (input.empty() || input.size() > kMaxEnglishWordLength) {
    return false;
  }
  bool has_letter = false;
  for (const unsigned char c : input) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
      has_letter = true;
      continue;
    }
    if (c == '\'' || c == '-') {
      continue;
    }
    return false;
  }
  return has_letter;
}

std::string LowerAscii(absl::string_view input) {
  std::string result(input);
  for (char& c : result) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return result;
}

std::string UpperAscii(absl::string_view input) {
  std::string result(input);
  for (char& c : result) {
    if (c >= 'a' && c <= 'z') {
      c = static_cast<char>(c - 'a' + 'A');
    }
  }
  return result;
}

bool IsAllUpperAscii(absl::string_view input) {
  bool has_letter = false;
  for (const char c : input) {
    if (c >= 'a' && c <= 'z') {
      return false;
    }
    if (c >= 'A' && c <= 'Z') {
      has_letter = true;
    }
  }
  return has_letter;
}

bool IsTitleAscii(absl::string_view input) {
  if (input.empty() || input.front() < 'A' || input.front() > 'Z') {
    return false;
  }
  for (size_t i = 1; i < input.size(); ++i) {
    const char c = input[i];
    if (c >= 'A' && c <= 'Z') {
      return false;
    }
  }
  return true;
}

std::string ApplyInputCase(absl::string_view input,
                           absl::string_view canonical) {
  if (IsAllUpperAscii(input)) {
    return UpperAscii(canonical);
  }
  std::string result(canonical);
  if (IsTitleAscii(input) && !result.empty() && result.front() >= 'a' &&
      result.front() <= 'z') {
    result.front() = static_cast<char>(result.front() - 'a' + 'A');
  }
  return result;
}

absl::string_view CanonicalValue(absl::string_view key) {
  for (const ManualWordEntry& entry : kManualWords) {
    if (entry.key == key) {
      return entry.value;
    }
  }
  return key;
}

bool HasCandidateValue(const Segment& segment, absl::string_view value) {
  for (const converter::Candidate* candidate : segment.candidates()) {
    if (candidate != nullptr && candidate->value == value) {
      return true;
    }
  }
  return false;
}

bool HasExactGeneratedWord(absl::string_view key) {
  const auto begin = std::begin(kEnglishWordDictionary);
  const auto end = std::end(kEnglishWordDictionary);
  const auto it = std::lower_bound(
      begin, end, key,
      [](const EnglishWordData& entry, absl::string_view value) {
        return absl::string_view(entry.word) < value;
      });
  return it != end && absl::string_view(it->word) == key;
}

bool HasExactWord(absl::string_view key) {
  for (const ManualWordEntry& entry : kManualWords) {
    if (entry.key == key) {
      return true;
    }
  }
  return HasExactGeneratedWord(key);
}

bool ShouldIncludePrefixWord(absl::string_view prefix, absl::string_view word) {
  if (prefix.find('\'') == absl::string_view::npos &&
      absl::EndsWith(word, "'s")) {
    return false;
  }
  return true;
}

bool IsPluralCompletion(absl::string_view prefix, absl::string_view word,
                        size_t dictionary_index) {
  const absl::string_view suffix = word.substr(prefix.size());
  const uint64_t flags =
      kPluralCompletionFlags[dictionary_index / 32] >>
      ((dictionary_index % 32) * 2);
  return (suffix == "s" && (flags & 1) != 0) ||
         (suffix == "es" && (flags & 2) != 0);
}

void AddRankedPrefixWords(absl::string_view prefix,
                          std::vector<RankedWord>* result) {
  for (const ManualWordEntry& entry : kManualWords) {
    if (absl::StartsWith(entry.key, prefix) &&
        ShouldIncludePrefixWord(prefix, entry.key)) {
      result->push_back({entry.key, entry.value, entry.tier, 0});
    }
  }

  const auto begin = std::begin(kEnglishWordDictionary);
  const auto end = std::end(kEnglishWordDictionary);
  auto it = std::lower_bound(
      begin, end, prefix,
      [](const EnglishWordData& entry, absl::string_view value) {
        return absl::string_view(entry.word) < value;
      });

  // The matching range is contiguous because the generated dictionary is
  // lexicographically sorted. Scan the entire prefix range, then rank globally.
  for (; it != end && absl::StartsWith(it->word, prefix); ++it) {
    const absl::string_view word(it->word);
    if (!ShouldIncludePrefixWord(prefix, word)) {
      continue;
    }
    result->push_back(
        {word, CanonicalValue(word), it->tier, 0,
         IsPluralCompletion(prefix, word, static_cast<size_t>(it - begin))});
  }
}

int BoundedDamerauLevenshtein(absl::string_view source,
                              absl::string_view target,
                              int max_distance) {
  const int source_size = static_cast<int>(source.size());
  const int target_size = static_cast<int>(target.size());
  if (std::abs(source_size - target_size) > max_distance) {
    return max_distance + 1;
  }
  if (source_size > static_cast<int>(kMaxEnglishWordLength) ||
      target_size > static_cast<int>(kMaxEnglishWordLength)) {
    return max_distance + 1;
  }

  std::array<int, kMaxEnglishWordLength + 1> previous_previous{};
  std::array<int, kMaxEnglishWordLength + 1> previous{};
  std::array<int, kMaxEnglishWordLength + 1> current{};

  for (int j = 0; j <= target_size; ++j) {
    previous[j] = j;
  }

  for (int i = 1; i <= source_size; ++i) {
    current[0] = i;
    int row_min = current[0];
    for (int j = 1; j <= target_size; ++j) {
      const int substitution_cost =
          source[i - 1] == target[j - 1] ? 0 : 1;
      current[j] = std::min(
          {previous[j] + 1, current[j - 1] + 1,
           previous[j - 1] + substitution_cost});

      if (i > 1 && j > 1 && source[i - 1] == target[j - 2] &&
          source[i - 2] == target[j - 1]) {
        current[j] = std::min(current[j], previous_previous[j - 2] + 1);
      }
      row_min = std::min(row_min, current[j]);
    }

    if (row_min > max_distance) {
      return max_distance + 1;
    }
    previous_previous.swap(previous);
    previous.swap(current);
  }

  return previous[target_size];
}

void AddSpellingMatches(absl::string_view input,
                        std::vector<RankedWord>* result) {
  const int max_distance = input.size() <= 4 ? 1 : 2;

  for (const ManualWordEntry& entry : kManualWords) {
    const int distance =
        BoundedDamerauLevenshtein(input, entry.key, max_distance);
    if (distance > 0 && distance <= max_distance) {
      result->push_back({entry.key, entry.value, entry.tier, distance});
    }
  }

  for (const EnglishWordData& entry : kEnglishWordDictionary) {
    const absl::string_view word(entry.word);
    if (entry.tier > kMaxSpellingTier ||
        std::abs(static_cast<int>(word.size()) -
                 static_cast<int>(input.size())) > max_distance) {
      continue;
    }
    const int distance =
        BoundedDamerauLevenshtein(input, word, max_distance);
    if (distance > 0 && distance <= max_distance) {
      result->push_back(
          {word, CanonicalValue(word), entry.tier, distance});
    }
  }
}

size_t InsertCandidate(Segment* segment, size_t position,
                       absl::string_view input,
                       const RankedWord& ranked_word,
                       absl::string_view description,
                       bool spelling_correction) {
  const std::string value = ApplyInputCase(input, ranked_word.value);
  if (HasCandidateValue(*segment, value)) {
    return position;
  }

  position = std::min(position, segment->candidates_size());
  converter::Candidate* candidate = segment->insert_candidate(position);
  candidate->key = std::string(input);
  candidate->content_key = candidate->key;
  candidate->value = value;
  candidate->content_value = candidate->value;
  candidate->description = std::string(description);
  candidate->attributes |= converter::Attribute::NO_VARIANTS_EXPANSION;
  if (spelling_correction) {
    candidate->attributes |= converter::Attribute::SPELLING_CORRECTION;
    candidate->prefix = "→ ";
  }
  return position + 1;
}

bool AddPrefixCandidates(absl::string_view raw_input,
                         absl::string_view lower_input,
                         Segment* segment) {
  if (lower_input.size() < 2) {
    return false;
  }

  std::vector<RankedWord> matches;
  AddRankedPrefixWords(lower_input, &matches);
  std::sort(matches.begin(), matches.end(),
            [lower_input](const RankedWord& lhs, const RankedWord& rhs) {
              // The typed word may only exist as a transliteration candidate.
              // Keep a dictionary match ahead of its longer completions.
              const bool lhs_exact = lhs.key == lower_input;
              const bool rhs_exact = rhs.key == lower_input;
              if (lhs_exact != rhs_exact) {
                return lhs_exact;
              }
              if (lhs.is_plural_completion != rhs.is_plural_completion) {
                return !lhs.is_plural_completion;
              }
              if (lhs.tier != rhs.tier) {
                return lhs.tier < rhs.tier;
              }
              const size_t lhs_remaining = lhs.key.size() - lower_input.size();
              const size_t rhs_remaining = rhs.key.size() - lower_input.size();
              if (lhs_remaining != rhs_remaining) {
                return lhs_remaining < rhs_remaining;
              }
              return lhs.key < rhs.key;
            });

  const auto first_plural = std::find_if(
      matches.begin(), matches.end(),
      [](const RankedWord& word) { return word.is_plural_completion; });
  const bool has_plural = first_plural != matches.end();
  size_t insert_position = std::min<size_t>(1, segment->candidates_size());
  // Preserve the converter's first candidate, unless it is the specific
  // plural that should move down. Do not move a Japanese leading candidate.
  if (insert_position != 0 &&
      std::any_of(first_plural, matches.end(), [&](const RankedWord& word) {
        return segment->candidate(0).value ==
               ApplyInputCase(raw_input, word.value);
      })) {
    insert_position = 0;
  }
  std::vector<std::string> selected_values;
  bool modified = false;
  for (const RankedWord& word : matches) {
    const std::string value = ApplyInputCase(raw_input, word.value);
    if (std::find(selected_values.begin(), selected_values.end(), value) !=
        selected_values.end()) {
      continue;
    }
    if (selected_values.size() >= kMaxPrefixCandidates) {
      break;
    }
    // Keep one slot at the bottom for a true plural instead of hiding it
    // entirely when there are many other completions.
    if (has_plural && !word.is_plural_completion &&
        selected_values.size() == kMaxPrefixCandidates - 1) {
      continue;
    }
    selected_values.push_back(value);

    // Tab reuses the previous suggestion segment before rewriting it again.
    // Existing completions must occupy their ranked slots and count towards
    // the limit; otherwise new matches push them off the first candidate page.
    size_t existing = 0;
    while (existing < segment->candidates_size() &&
           segment->candidate(existing).value != value) {
      ++existing;
    }
    if (existing < segment->candidates_size()) {
      if (existing >= insert_position) {
        if (existing != insert_position) {
          segment->move_candidate(existing, insert_position);
          modified = true;
        }
        ++insert_position;
      }
      continue;
    }
    insert_position = InsertCandidate(segment, insert_position, raw_input, word,
                                      "英単語補完", false);
    modified = true;
  }
  return modified;
}

bool AddSpellingCandidates(absl::string_view raw_input,
                           absl::string_view lower_input,
                           Segment* segment) {
  if (lower_input.size() < 3 || HasExactWord(lower_input)) {
    return false;
  }

  std::vector<RankedWord> matches;
  AddSpellingMatches(lower_input, &matches);
  std::sort(matches.begin(), matches.end(),
            [lower_input](const RankedWord& lhs, const RankedWord& rhs) {
              if (lhs.distance != rhs.distance) {
                return lhs.distance < rhs.distance;
              }
              if (lhs.tier != rhs.tier) {
                return lhs.tier < rhs.tier;
              }
              const int lhs_length_delta = std::abs(
                  static_cast<int>(lhs.key.size()) -
                  static_cast<int>(lower_input.size()));
              const int rhs_length_delta = std::abs(
                  static_cast<int>(rhs.key.size()) -
                  static_cast<int>(lower_input.size()));
              if (lhs_length_delta != rhs_length_delta) {
                return lhs_length_delta < rhs_length_delta;
              }
              return lhs.key < rhs.key;
            });

  size_t insert_position = std::min<size_t>(1, segment->candidates_size());
  size_t inserted = 0;
  for (const RankedWord& word : matches) {
    const size_t old_position = insert_position;
    insert_position = InsertCandidate(segment, insert_position, raw_input, word,
                                      "英語スペル候補", true);
    if (insert_position != old_position &&
        ++inserted >= kMaxSpellingCandidates) {
      break;
    }
  }
  return inserted > 0;
}

bool IsPredictionRequest(RequestType request_type) {
  return request_type == RequestType::PREDICTION ||
         request_type == RequestType::SUGGESTION ||
         request_type == RequestType::PARTIAL_PREDICTION ||
         request_type == RequestType::PARTIAL_SUGGESTION;
}

}  // namespace

int EnglishWordDictionaryRewriter::capability(
    const ConversionRequest& request) const {
  int capability = RewriterInterface::NOT_AVAILABLE;
  if (request.config().use_english_word_dictionary()) {
    capability |= RewriterInterface::PREDICTION | RewriterInterface::SUGGESTION;
  }
  if (request.config().use_english_spelling_correction()) {
    capability |= RewriterInterface::CONVERSION;
  }
  return capability;
}

bool EnglishWordDictionaryRewriter::Rewrite(const ConversionRequest& request,
                                            Segments* segments) const {
  const bool completion_enabled =
      request.config().use_english_word_dictionary();
  const bool spelling_enabled =
      request.config().use_english_spelling_correction();
  if (!completion_enabled && !spelling_enabled) {
    return false;
  }

  std::string composer_raw_input;
  if (segments->conversion_segments_size() == 1) {
    // Romaji keystrokes alone do not indicate English input: "areha" is
    // ordinary Japanese "あれは". Only recover the raw spelling when the
    // displayed composition still contains alphabet characters (e.g. "gith").
    // Explicit ASCII segment keys remain usable without a composer.
    if (Util::ContainsScriptType(request.composer().GetStringForPreedit(),
                                 Util::ALPHABET)) {
      composer_raw_input = request.composer().GetRawString();
    }
  }

  bool modified = false;
  for (Segment& segment : segments->conversion_segments()) {
    const absl::string_view raw_input =
        IsAsciiWordInput(composer_raw_input)
            ? absl::string_view(composer_raw_input)
            : absl::string_view(segment.key());
    if (!IsAsciiWordInput(raw_input)) {
      continue;
    }
    const std::string lower_input = LowerAscii(raw_input);

    if (completion_enabled && IsPredictionRequest(request.request_type())) {
      modified |= AddPrefixCandidates(raw_input, lower_input, &segment);
    }

    if (spelling_enabled &&
        request.request_type() == RequestType::CONVERSION) {
      modified |= AddSpellingCandidates(raw_input, lower_input, &segment);
    }
  }
  return modified;
}

}  // namespace mozc
