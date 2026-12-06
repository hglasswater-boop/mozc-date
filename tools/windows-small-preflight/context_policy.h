// Experimental policy port. No dependency on Windows, Mozc, or llama.
#ifndef MOZC_DATE_CONTEXT_POLICY_H_
#define MOZC_DATE_CONTEXT_POLICY_H_
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <vector>

namespace mozc_date {
struct RankedScore {
  std::string_view word;
  std::size_t original_index;
  double contextual_raw;
  double contextual_avg;
  double baseline_raw;
  double baseline_avg;
  bool valid;
};
inline std::size_t Codepoints(std::string_view text) {
  std::size_t n = 0;
  for (unsigned char c : text) {
    if ((c & 0xc0) != 0x80) ++n;
  }
  return n;
}

// Input is an already validated exact-reading subset, starting with the
// original first candidate. Returns the original index, never a new word.
inline std::size_t SelectCandidate(std::string_view reading,
                                   const std::vector<RankedScore>& rows) {
  if (reading.empty() || rows.size() < 2 || rows.size() > 64 ||
      rows.front().original_index != 0) return 0;
  constexpr std::array<double, 7> kWeights = {0.7064160578362708, 0.4139756075554477, 0.779017602540704, 0.4475490204295424, -0.05829572315158921, -0.015753953457128714, -0.15588764246732006};
  constexpr double kMargin = 0.30;
  const auto& b = rows.front();
  const auto base_size = static_cast<double>(Codepoints(b.word));
  double best = 0, next = 0, winning_gain = 0;
  std::size_t winner = 0, previous = 0;
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const auto& c = rows[i];
    if (!c.valid || c.word.empty() || c.original_index >= 64 ||
        (i && c.original_index <= previous) ||
        !std::isfinite(c.contextual_raw) || !std::isfinite(c.contextual_avg) ||
        !std::isfinite(c.baseline_raw) || !std::isfinite(c.baseline_avg)) return 0;
    previous = c.original_index;
    const double r = c.contextual_raw - b.contextual_raw;
    const double u = c.contextual_avg - b.contextual_avg;
    const double gr = r - c.baseline_raw + b.baseline_raw;
    const double gu = u - c.baseline_avg + b.baseline_avg;
    const std::array<double, 7> f = {
        r / 4, u / 3, gr / 4, gu / 3, std::log1p(c.original_index) / 2,
        (static_cast<double>(Codepoints(c.word)) - base_size) / 3,
        double(c.word == reading) - double(b.word == reading)};
    double score = 0;
    for (std::size_t j = 0; j < f.size(); ++j) score += kWeights[j] * f[j];
    if (!std::isfinite(score)) return 0;
    if (score > best) {
      next = best;
      best = score;
      winning_gain = gr;
      winner = c.original_index;
    } else if (score > next) {
      next = score;
    }
  }
  return best - next >= kMargin && winning_gain > 0 ? winner : 0;
}
}  // namespace mozc_date
#endif
