#include <chrono>
#include <exception>
#include <iostream>
#include <string>
#include <vector>
#include "zenz/runner.hpp"
#include "context_policy.h"

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3) return 2;
  const bool native_rank = argc == 3 && std::string_view(argv[2]) == "--rank";
  if (argc == 3 && !native_rank) return 2;
  try {
    kk::zenz::Runner::Options opt;
    opt.model_path = argv[1];
    opt.threads = 4;
    kk::zenz::Runner runner(opt);
    for (std::string line; std::getline(std::cin, line);) {
      std::vector<std::string> cols;
      size_t pos = 0;
      for (size_t end; (end = line.find('\t', pos)) != std::string::npos; pos = end + 1) {
        cols.push_back(line.substr(pos, end-pos));
      }
      cols.push_back(line.substr(pos));
      if (cols.size() < 4) return 3;
      std::vector<std::string> candidates(cols.begin()+3, cols.end());
      auto start = std::chrono::steady_clock::now();
      const auto results = runner.score_candidates(
          cols[2], candidates, kk::zenz::ScoreMode::WholeCandidate, &cols[1]);
      auto ms = std::chrono::duration<double,std::milli>(
          std::chrono::steady_clock::now()-start).count();
      if (native_rank) {
        const std::string blank;
        const auto baseline = runner.score_candidates(
            cols[2], candidates, kk::zenz::ScoreMode::WholeCandidate, &blank);
        if (results.size() != candidates.size() ||
            baseline.size() != candidates.size()) return 4;
        std::vector<mozc_date::RankedScore> rows;
        rows.reserve(candidates.size());
        for (size_t i = 0; i < candidates.size(); ++i) {
          const auto& a = results[i];
          const auto& b = baseline[i];
          rows.push_back({candidates[i], i, a.raw_logprob, a.avg_logprob,
                          b.raw_logprob, b.avg_logprob, a.ok && b.ok});
        }
        std::cout << cols[0] << '\t'
                  << mozc_date::SelectCandidate(cols[2], rows) << '\n';
        std::cout.flush();
        continue;
      }
      for (size_t i=0; i<results.size(); ++i) {
        const auto& r = results[i];
        std::cout << cols[0] << '\t' << i << '\t' << r.ok << '\t'
                  << r.raw_logprob << '\t' << r.avg_logprob << '\t' << ms << '\n';
      }
      std::cout.flush();
    }
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
