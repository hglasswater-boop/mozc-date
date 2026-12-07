#include "context_policy.h"
#include "zenz/runner.hpp"

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

// ABI v2 keeps index 0 distinct from an unavailable or failed inference.
// No callbacks, COM, network, or input logging.
constexpr unsigned kRankFailed = std::numeric_limits<unsigned>::max();
extern "C" __declspec(dllexport) unsigned __cdecl MozcDateRankContextV2(
    const char* model_path, const char* context, const char* reading,
    const char* const* words, unsigned count) noexcept {
  try {
    if (!model_path || !context || !reading || !words || count < 2 ||
        count > 12) return kRankFailed;
    const std::string left(context), kana(reading);
    if (left.empty() || left.size() > 576 || kana.empty() || kana.size() > 96)
      return kRankFailed;
    std::vector<std::string> candidates;
    candidates.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
      if (!words[i]) return kRankFailed;
      candidates.emplace_back(words[i]);
      if (candidates.back().empty() || candidates.back().size() > 128)
        return kRankFailed;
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
    if (a.size() != count || b.size() != count) return kRankFailed;
    std::vector<mozc_date::RankedScore> scores;
    scores.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
      if (!a[i].ok || !b[i].ok || !std::isfinite(a[i].raw_logprob) ||
          !std::isfinite(a[i].avg_logprob) || !std::isfinite(b[i].raw_logprob) ||
          !std::isfinite(b[i].avg_logprob)) {
        return kRankFailed;
      }
      scores.push_back({candidates[i], i, a[i].raw_logprob, a[i].avg_logprob,
                        b[i].raw_logprob, b[i].avg_logprob, a[i].ok && b[i].ok});
    }
    return static_cast<unsigned>(mozc_date::SelectCandidate(kana, scores));
  } catch (...) {
    return kRankFailed;
  }
}

extern "C" __declspec(dllexport) unsigned __cdecl MozcDateRankContextV1(
    const char* model_path, const char* context, const char* reading,
    const char* const* words, unsigned count) noexcept {
  const unsigned index =
      MozcDateRankContextV2(model_path, context, reading, words, count);
  return index == kRankFailed ? 0 : index;
}
