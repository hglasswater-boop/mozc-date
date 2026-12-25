#ifndef MOZC_ENGINE_CONTEXT_AI_CONVERSION_H_
#define MOZC_ENGINE_CONTEXT_AI_CONVERSION_H_

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "absl/strings/string_view.h"
#include "converter/segments.h"

namespace mozc::engine {

inline constexpr std::chrono::milliseconds ContextAiWaitDuration(int ms) {
  return std::chrono::milliseconds(std::clamp(ms, 50, 1000));
}

struct ContextAiConversion {
  size_t target_segment;
  std::string left;
  std::string reading;
  std::vector<std::string> words;
  std::vector<int> indices;
};

// Called only after TSF has confirmed that the field can use contextual AI.
// Reranks at most one segment, without composing new text or altering segment
// boundaries. Protected target results and special protections take priority.
// An earlier segment's unselected personal alternatives and its automatically
// learned first choice remain frozen without vetoing an unrelated target.
std::optional<ContextAiConversion> BuildContextAiConversion(
    const converter::Segments& segments, absl::string_view committed_left,
    size_t max_candidates = 12);

// Same safety checks as offline replay. Keep the top three eligible words
// and at most one distinct alternative from the first twelve.
std::optional<ContextAiConversion> BuildLiveContextAiConversion(
    const converter::Segments& segments, absl::string_view committed_left);

}  // namespace mozc::engine

#endif  // MOZC_ENGINE_CONTEXT_AI_CONVERSION_H_
