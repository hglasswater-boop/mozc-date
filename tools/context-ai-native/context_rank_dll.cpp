#include "context_policy.h"
#include "zenz/runner.hpp"

#include <memory>
#include <string>
#include <vector>

// ABI v1, called solely on the IME's dedicated scorer thread. No callbacks,
// COM, network, or input logging. A failed comparison selects index 0.
extern "C" __declspec(dllexport) unsigned __cdecl MozcDateRankContextV1(
    const char* model_path, const char* context, const char* reading,
    const char* const* words, unsigned count) noexcept {
  try {
    if (!model_path || !context || !reading || !words || count < 2 ||
        count > 12) return 0;
    const std::string left(context), kana(reading);
    if (left.empty() || left.size() > 576 || kana.empty() || kana.size() > 96)
      return 0;
    std::vector<std::string> candidates;
    candidates.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
      if (!words[i]) return 0;
      candidates.emplace_back(words[i]);
      if (candidates.back().empty() || candidates.back().size() > 128)
        return 0;
    }
    static thread_local std::unique_ptr<kk::zenz::Runner> runner;
    if (!runner) {
      kk::zenz::Runner::Options options;
      options.model_path = model_path;
      options.threads = 4;
      runner = std::make_unique<kk::zenz::Runner>(options);
    }
    const std::string empty;
    const auto a = runner->score_candidates(kana, candidates,
        kk::zenz::ScoreMode::WholeCandidate, &left);
    const auto b = runner->score_candidates(kana, candidates,
        kk::zenz::ScoreMode::WholeCandidate, &empty);
    if (a.size() != count || b.size() != count) return 0;
    std::vector<mozc_date::RankedScore> scores;
    scores.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
      scores.push_back({candidates[i], i, a[i].raw_logprob, a[i].avg_logprob,
                        b[i].raw_logprob, b[i].avg_logprob, a[i].ok && b[i].ok});
    }
    return static_cast<unsigned>(mozc_date::SelectCandidate(kana, scores));
  } catch (...) {
    return 0;
  }
}
