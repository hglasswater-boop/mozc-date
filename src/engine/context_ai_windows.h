#ifndef MOZC_ENGINE_CONTEXT_AI_WINDOWS_H_
#define MOZC_ENGINE_CONTEXT_AI_WINDOWS_H_

#include <chrono>
#include <string>
#include <vector>

namespace mozc::engine {
// A result is only used by its synchronous caller before the deadline.
// The background worker never sees or mutates a Mozc session.
unsigned RankContextWithDeadline(std::string left, std::string reading,
                                  std::vector<std::string> words,
                                  std::chrono::milliseconds timeout);
}  // namespace mozc::engine

#endif
