// Offline only: read the versioned synthetic fixture rows from stdin.
// Output numeric scores, not text. Not linked into the IME or DLL.
#include "context_policy.h"
#include "zenz/runner.hpp"
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
  if (argc != 2) return 1;
  kk::zenz::Runner::Options options;
  options.model_path = argv[1];
  options.threads = 4;
  kk::zenz::Runner runner(options);
  std::cout << std::setprecision(17);
  for (std::string line; std::getline(std::cin, line);) {
    std::istringstream stream(line);
    std::vector<std::string> cols;
    for (std::string col; std::getline(stream, col, '\t');)
      cols.push_back(col);
    if (cols.size() < 5 || cols.size() > 15) return 2;
    std::vector<std::string> words(cols.begin() + 3, cols.end());
    const auto result = runner.score_pair(cols[1], words, cols[0]);
    if (result.size() != words.size() * 2) return 3;
    std::vector<mozc_date::RankedScore> rows;
    for (size_t i = 0; i < words.size(); ++i) {
      const auto& a = result[i];
      const auto& b = result[i + words.size()];
      if (!a.ok || !b.ok) return 4;
      rows.push_back({words[i], i, a.raw_logprob, a.avg_logprob,
                      b.raw_logprob, b.avg_logprob, true});
      std::cout << a.raw_logprob << ' ' << a.avg_logprob << ' '
                << b.raw_logprob << ' ' << b.avg_logprob << ' ';
    }
    std::cout << mozc_date::SelectCandidate(cols[1], rows) << '\n';
  }
}
