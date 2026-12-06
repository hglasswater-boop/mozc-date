#include "context_policy.h"
#include <limits>

int main() {
  using mozc_date::RankedScore;
  using mozc_date::SelectCandidate;
  const RankedScore base{"立てる", 0, -9.0, -3.0, -8.0, -3.0, true};
  const RankedScore better{"建てる", 2, -1.0, -0.5, -10.0, -4.0, true};
  if (SelectCandidate("たてる", {base, better}) != 2) return 1;
  auto bad = better;
  bad.valid = false;
  if (SelectCandidate("たてる", {base, bad}) != 0) return 2;
  bad = better;
  bad.contextual_raw = std::numeric_limits<double>::quiet_NaN();
  if (SelectCandidate("たてる", {base, bad}) != 0) return 3;
  bad = better;
  bad.baseline_raw = 2;
  if (SelectCandidate("たてる", {base, bad}) != 0) return 4;
  bad = better;
  bad.original_index = 3;
  if (SelectCandidate("たてる", {base, better, bad}) != 0) return 5;
  if (SelectCandidate("たてる", {better}) != 0) return 6;
  if (mozc_date::Codepoints("満開🌸") != 3) return 7;
}
