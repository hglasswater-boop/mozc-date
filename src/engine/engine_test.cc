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

#include "engine/engine.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/check.h"
#include "absl/strings/string_view.h"
#include "base/util.h"
#include "converter/attribute.h"
#include "data_manager/data_manager.h"
#include "data_manager/testing/mock_data_manager.h"
#include "dictionary/dictionary_interface.h"
#include "dictionary/dictionary_token.h"
#include "converter/converter_interface.h"
#include "converter/segments.h"
#include "engine/modules.h"
#include "engine/supplemental_model_interface.h"
#include "protocol/engine_builder.pb.h"
#include "protocol/config.pb.h"
#include "request/conversion_request.h"
#include "testing/gunit.h"
#include "testing/mozctest.h"

namespace mozc {
namespace engine {

namespace {

class SupplementalModelForTesting : public engine::SupplementalModelInterface {
};

constexpr absl::string_view kMockMagicNumber = "MOCK";
constexpr absl::string_view kOssMagicNumber = "\xEFMOZC\x0D\x0A";
constexpr int kMiddlePriority = 50;
// Read a top conversion path without changing any candidate or segment.
// A cut is usable only if both reading and value end at the same boundary.
struct PathPart {
  std::string key;
  std::string value;
};

std::vector<PathPart> TopPath(const converter::Segments& segments,
                              size_t first_rank = 0) {
  std::vector<PathPart> path;
  for (size_t i = 0; i < segments.conversion_segments_size();) {
    const auto& segment = segments.conversion_segment(i);
    const size_t rank = i == 0 ? first_rank : 0;
    if (rank >= segment.candidates_size()) return {};
    const auto& candidate = segment.candidate(rank);
    const size_t span = candidate.effective_converted_segment_count();
    if (span > segments.conversion_segments_size() - i) return {};
    std::vector<PathPart> inner;
    std::string key, value;
    if (!candidate.inner_segment_boundary.empty()) {
      for (const auto& part : candidate.inner_segments()) {
        if (part.GetKey().empty() || part.GetValue().empty()) return {};
        key.append(part.GetKey());
        value.append(part.GetValue());
        inner.push_back(
            {std::string(part.GetKey()), std::string(part.GetValue())});
      }
    }
    if (!inner.empty() && key == candidate.key && value == candidate.value) {
      path.insert(path.end(), inner.begin(), inner.end());
    } else {
      path.push_back({candidate.key, candidate.value});
    }
    i += span;
  }
  return path;
}

std::string Surface(const std::vector<PathPart>& path) {
  std::string value;
  for (const auto& part : path) value.append(part.value);
  return value;
}

std::optional<std::string> IsolateContinuation(
    const std::vector<PathPart>& path, absl::string_view prefix_key,
    absl::string_view prefix_surface, absl::string_view suffix_key) {
  if (prefix_key.empty() || prefix_surface.empty() || suffix_key.empty()) {
    return std::nullopt;
  }
  std::string pkey, pvalue, skey, svalue;
  bool cut = false;
  for (const auto& part : path) {
    if (part.key.empty() || part.value.empty()) return std::nullopt;
    if (cut) {
      skey.append(part.key);
      svalue.append(part.value);
    } else {
      pkey.append(part.key);
      pvalue.append(part.value);
      if (!prefix_key.starts_with(pkey) || !prefix_surface.starts_with(pvalue)) {
        return std::nullopt;
      }
      cut = prefix_key == pkey && prefix_surface == pvalue;
    }
  }
  if (!cut || skey != suffix_key || svalue.empty()) return std::nullopt;
  return svalue;
}

bool ProtectedContinuation(const converter::Segments& segments) {
  if (segments.conversion_segments_size() == 0) return true;
  using A = converter::Attribute;
  constexpr uint32_t kGuard =
      A::USER_DICTIONARY | A::USER_HISTORY_PREDICTION |
      A::USER_SEGMENT_HISTORY_REWRITER | A::NO_MODIFICATION |
      A::COMMAND_CANDIDATE | A::RERANKED;
  constexpr uint32_t kDateFlags = A::NO_LEARNING | A::NO_VARIANTS_EXPANSION;
  for (const auto& segment : segments.conversion_segments()) {
    for (size_t i = 0; i < segment.candidates_size(); ++i) {
      const auto& candidate = segment.candidate(i);
      if ((candidate.attributes & kGuard) != 0 ||
          (candidate.category == converter::Candidate::OTHER &&
           (candidate.attributes & kDateFlags) == kDateFlags)) {
        return true;
      }
    }
  }
  return false;
}

// Test-only donor pool: exact-reading dictionary tokens, not converted
// segments. Keep each token intact; never insert it into a live candidate list.
class ExactContextProbe : public dictionary::DictionaryInterface::Callback {
 public:
  explicit ExactContextProbe(absl::string_view reading) : reading_(reading) {}
  ResultType OnKey(absl::string_view key) override {
    if (AtLimit()) return TRAVERSE_DONE;
    return key == reading_ ? TRAVERSE_CONTINUE : TRAVERSE_NEXT_KEY;
  }
  ResultType OnToken(absl::string_view, absl::string_view actual_key,
                     dictionary::Token token) override {
    if (AtLimit()) return TRAVERSE_DONE;
    ++visited_;
    constexpr auto kExcluded = dictionary::Token::SPELLING_CORRECTION |
                               dictionary::Token::USER_DICTIONARY |
                               dictionary::Token::SUFFIX_DICTIONARY;
    if (token.key == reading_ && actual_key == reading_ &&
        !token.value.empty() && (token.attributes & kExcluded) == 0 &&
        seen_.insert(token.value).second) {
      tokens.push_back(std::move(token));
    }
    return AtLimit() ? TRAVERSE_DONE : TRAVERSE_CONTINUE;
  }

  std::vector<dictionary::Token> tokens;

 private:
  bool AtLimit() const { return visited_ >= 48 || tokens.size() >= 12; }

  absl::string_view reading_;
  size_t visited_ = 0;
  std::set<std::string> seen_;
};
}  // namespace

class EngineTest : public ::testing::Test {
 protected:
  EngineTest() {
    const std::string mock_path =
        testing::GetSourcePath({"data_manager", "testing", "mock_mozc.data"});
    mock_request_.set_file_path(mock_path);
    mock_request_.set_magic_number(kMockMagicNumber);
    mock_request_.set_priority(kMiddlePriority);

    const std::string oss_path =
        testing::GetSourcePath({"data_manager", "oss", "mozc.data"});
    oss_request_.set_file_path(oss_path);
    oss_request_.set_magic_number(kOssMagicNumber);
    oss_request_.set_priority(kMiddlePriority);

    const std::string invalid_path =
        testing::GetSourcePath({"data_manager", "invalid", "mozc.data"});
    invalid_path_request_.set_file_path(invalid_path);
    invalid_path_request_.set_magic_number(kOssMagicNumber);
    invalid_path_request_.set_priority(kMiddlePriority);

    invalid_data_request_.set_file_path(mock_path);
    invalid_data_request_.set_magic_number(kOssMagicNumber);
    invalid_data_request_.set_priority(kMiddlePriority);

    mock_version_ = DataManager::CreateFromFile(mock_request_.file_path(),
                                                mock_request_.magic_number())
                        .value()
                        ->GetDataVersion();
    oss_version_ = DataManager::CreateFromFile(oss_request_.file_path(),
                                               oss_request_.magic_number())
                       .value()
                       ->GetDataVersion();
  }

  void SetUp() override {
    engine_ = Engine::CreateEngine();
    engine_->SetAlwaysWaitForTesting(true);
  }

  std::unique_ptr<Engine> engine_;

  std::string mock_version_;
  std::string oss_version_;

  EngineReloadRequest mock_request_;
  EngineReloadRequest oss_request_;
  EngineReloadRequest invalid_path_request_;
  EngineReloadRequest invalid_data_request_;
};

TEST_F(EngineTest, ReloadModulesTest) {
  std::unique_ptr<Modules> modules =
      engine::Modules::Create(std::make_unique<testing::MockDataManager>())
          .value();

  CHECK_OK(engine_->ReloadModules(std::move(modules)));
}

TEST(ExactContextProbeTest, RejectsInvalidOrDuplicateTokensAndKeepsMetadata) {
  using dictionary::Token;
  ExactContextProbe probe("かく");
  probe.OnToken("かく", "かいた", Token("かく", "書く"));
  probe.OnToken("かく", "かく", Token("かき", "書き"));
  probe.OnToken("かく", "かく",
                Token("かく", "各", 12, 3, 4, Token::USER_DICTIONARY));
  probe.OnToken("かく", "かく",
                Token("かく", "書く", 15, 4, 7, Token::NONE));
  probe.OnToken("かく", "かく",
                Token("かく", "書く", 80, 41, 71, Token::NONE));
  ASSERT_EQ(probe.tokens.size(), 1);
  EXPECT_EQ(probe.tokens[0].key, "かく");
  EXPECT_EQ(probe.tokens[0].value, "書く");
  EXPECT_EQ(probe.tokens[0].cost, 15);
  EXPECT_EQ(probe.tokens[0].lid, 4);
  EXPECT_EQ(probe.tokens[0].rid, 7);
}

TEST(ExactContextProbeTest, CapsVisitsEvenWhenNothingIsAdded) {
  using Callback = dictionary::DictionaryInterface::Callback;
  ExactContextProbe probe("かく");
  for (int i = 0; i < 47; ++i) {
    EXPECT_EQ(probe.OnToken("かく", "かき", dictionary::Token("かき", "書き")),
              Callback::TRAVERSE_CONTINUE);
  }
  EXPECT_EQ(probe.OnToken("かく", "かき", dictionary::Token("かき", "書き")),
            Callback::TRAVERSE_DONE);
  EXPECT_EQ(probe.OnToken("かく", "かく", dictionary::Token("かく", "書く")),
            Callback::TRAVERSE_DONE);
  EXPECT_TRUE(probe.tokens.empty());
}

// A diagnostic, not an accuracy gate: compare identical requests with and
// without recovered editor history using the bundled production dictionary.
TEST_F(EngineTest, JapaneseEditorContextComparison) {
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));
  const auto ime_converter = engine_->GetConverter();
  struct Example {
    absl::string_view left;
    absl::string_view key;
    absl::string_view expected;
  };
  constexpr std::array<Example, 84> examples = {{
      {"ファイルに", "かく", "書く"},
      {"ファイルに", "かくが", "書くが"},
      {"ノートに", "かく", "書く"},
      {"絵を", "かく", "描く"},
      {"背中を", "かく", "掻く"},
      {"マグロを", "かいたい", "解体"},
      {"猫を", "かいたい", "飼いたい"},
      {"ドルを円に", "かえる", "換える"},
      {"家に", "かえる", "帰る"},
      {"電池を", "かえる", "替える"},
      // Fixed holdout, authored before reviewing its Mozc or model output.
      {"梯子を使って屋根に", "のぼる", "上る|登る"},
      {"山頂を目指して山に", "のぼる", "登る"},
      {"採決の前に委員会に", "はかる", "諮る"},
      {"定規で長さを", "はかる", "測る"},
      {"写真をアルバムに", "はる", "貼る"},
      {"新しいテントを", "はる", "張る"},
      {"窓から月が", "みえる", "見える"},
      {"資料の表と裏を", "みる", "見る"},
      {"宛先を確認して荷物を", "おくる", "送る"},
      {"家族と穏やかな日々を", "おくる", "送る"},
      {"地図を見ながら道を", "たずねる", "尋ねる"},
      {"母校を久しぶりに", "たずねる", "訪ねる"},
      {"価格を値下げして千円に", "さげる", "下げる"},
      {"鞄を肩から", "さげる", "提げる"},
      {"工事を進めるために人を", "あつめる", "集める"},
      {"暖房をつけて部屋を", "あたためる", "暖める"},
      {"電子レンジで弁当を", "あたためる", "温める"},
      {"寒いのでコートを", "きる", "着る"},
      {"紙をはさみで", "きる", "切る"},
      {"発表で具体例を", "あげる", "挙げる"},
      {"合格した友達を", "いわう", "祝う"},
      {"連絡ありがとう。明日また", "あう", "会う"},
      {"担当者: ", "やまだ", "山田"},
      {"2026/12/05 ", "どようび", "土曜日"},
      // Frozen follow-up set: not used for fitting/tuning the learned head.
      {"窓をそっと", "あける", "開ける"},
      {"会議のため午前を", "あける", "空ける"},
      {"長かった冬が", "あける", "明ける"},
      {"店のシャッターを", "しめる", "閉める"},
      {"ベルトを強く", "しめる", "締める"},
      {"市場の半分を", "しめる", "占める"},
      {"数字で割合を", "あらわす", "表す"},
      {"椅子の陰から姿を", "あらわす", "現す"},
      {"作家が本を", "あらわす", "著す"},
      {"時計の針を正午に", "あわせる", "合わせる"},
      {"ずっと会いたがっていた友人に", "あわせる", "会わせる"},
      {"新旧の二案を", "あわせる", "合わせる|併せる"},
      {"観客が席から", "たつ", "立つ"},
      {"彼と別れて三年が", "たつ", "経つ"},
      {"駅前に新しいビルが", "たつ", "建つ"},
      {"長年の悪習を", "たつ", "断つ"},
      {"北の方角を", "さす", "指す"},
      {"雨の中で傘を", "さす", "差す"},
      {"蚊が腕を", "さす", "刺す"},
      {"音楽を静かに", "きく", "聴く|聞く"},
      {"喉の痛みに薬が", "きく", "効く"},
      {"傾斜が緩くブレーキが", "きく", "効く|利く"},
      {"部屋の電灯を", "つける", "つける|点ける"},
      {"大根を塩に", "つける", "漬ける"},
      {"予定は", "きょう", "今日"},
      {"PC版の", "あした", "明日"},
      // Frozen previous-sentence validation set; no parameter tuning.
      {"水槽に濁りがある。まず水を", "すくう", "すくう|掬う"},
      {"海で溺れている人がいた。まず人を", "すくう", "救う"},
      {"書類の角が飛び出している。端を", "おる", "折る"},
      {"布の模様を決めた。まず布を", "おる", "織る"},
      {"看板は壁に固定した。反対側にも", "たてる", "立てる"},
      {"庭に新しい物置が要る。反対側にも", "たてる", "建てる"},
      {"紐が緩んでいる。最後に", "むすぶ", "結ぶ"},
      {"配線図で端子が空いている。最後に", "つなぐ", "つなぐ|繋ぐ"},
      {"道具が床に散らばっている。箱に", "おさめる", "収める"},
      {"市に支払う税金がある。今月中に", "おさめる", "納める"},
      {"十分に稽古を積んだ。茶道の奥義を", "おさめる", "修める"},
      {"小さな文字が見えない。レンズで", "かくだい", "拡大"},
      {"米が炊き上がった。器に", "もる", "盛る"},
      {"密室で相手を眠らせたかった。飲み物に薬を", "もる", "盛る"},
      {"塩味が少し強い。水で", "うすめる", "薄める"},
      {"当事者が過去の誤りを認めた。裁判所は", "ゆるす", "許す|赦す"},
      {"液の粘りが強い。液を加えて", "のばす", "伸ばす"},
      {"提出日が迫っている。締切を", "のばす", "延ばす"},
      {"背中が丸まっている。背筋を", "のばす", "伸ばす"},
      {"電車の時刻が迫っている。先に駅へ", "むかう", "向かう"},
      {"入院した友達が心配だ。見舞いの品を", "おみまい", "お見舞い"},
      {"畑はまだ凍っている。来月になれば雪が", "とける", "解ける|溶ける"},
      {"宿題の最後は難問だった。見直せば問題が", "とける", "解ける"},
      {"砂糖をコップに入れた。温めれば砂糖が", "とける", "溶ける"},
  }};
  const auto& lexicon = engine_->GetModulesForTesting().GetDictionary();
  for (const auto& example : examples) {
    const auto lookup = ConversionRequestBuilder()
                            .SetKey(example.key)
                            .SetRequestType(ConversionRequest::SUGGESTION)
                            .Build();
    ExactContextProbe exact(example.key);
    const auto lookup_start = std::chrono::steady_clock::now();
    lexicon.LookupExact(example.key, lookup.options(), &exact);
    const auto lookup_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - lookup_start);
    for (size_t rank = 0; rank < exact.tokens.size(); ++rank) {
      const auto& token = exact.tokens[rank];
      std::cout << "context_exact\t" << example.left << '\t' << example.key
                << '\t' << rank + 1 << '\t' << token.cost << '\t'
                << token.lid << '\t' << token.rid << '\t' << token.value
                << '\n';
    }
    std::cout << "context_exact_time\t" << example.left << '\t'
              << example.key << '\t' << lookup_us.count() << '\n';
    for (const auto type : {ConversionRequest::CONVERSION,
                            ConversionRequest::SUGGESTION}) {
      const ConversionRequest request = ConversionRequestBuilder()
                                            .SetKey(example.key)
                                            .SetRequestType(type)
                                            .Build();
      std::array<std::string, 2> top;
      bool restored = false;
      std::chrono::microseconds elapsed{};
      for (size_t mode = 0; mode < top.size(); ++mode) {
        converter::Segments segments;
        if (mode == 1) {
          const auto start = std::chrono::steady_clock::now();
          restored = ime_converter->ReconstructHistory(&segments, example.left);
          elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
              std::chrono::steady_clock::now() - start);
        }
        const bool ok = type == ConversionRequest::CONVERSION
                            ? ime_converter->StartConversion(request, &segments)
                            : ime_converter->StartPrediction(request, &segments);
        if (!ok) {
          continue;
        }
        for (const auto& segment : segments.conversion_segments()) {
          if (segment.candidates_size() > 0) {
            top[mode].append(segment.candidate(0).value);
          }
        }
        // Record exact-reading alternatives before experimenting with scoring.
        // For a segmented conversion, combine a first-segment candidate (which
        // may cover several segments) with the unchanged trailing top choices.
        if (segments.conversion_segments_size() == 0) {
          continue;
        }
        const auto& first = segments.conversion_segment(0);
        const size_t limit = first.candidates_size() < 12
                                 ? first.candidates_size()
                                 : 12;
        for (size_t rank = 0; rank < limit; ++rank) {
          const auto& candidate = first.candidate(rank);
          std::string key = candidate.key;
          std::string value = candidate.value;
          for (size_t j = candidate.effective_converted_segment_count();
               j < segments.conversion_segments_size(); ++j) {
            const auto& tail = segments.conversion_segment(j);
            if (tail.candidates_size() == 0) {
              break;
            }
            key.append(tail.candidate(0).key);
            value.append(tail.candidate(0).value);
          }
          if (key == example.key) {
            std::cout << "context_candidate\t"
                      << (type == ConversionRequest::CONVERSION ? "conversion"
                                                               : "suggestion")
                      << '\t' << example.left << '\t' << example.key << '\t'
                      << mode << '\t' << rank + 1 << '\t' << candidate.cost
                      << '\t' << value << '\n';
          }
        }
      }
      std::cout << (type == ConversionRequest::CONVERSION ? "conversion"
                                                           : "suggestion")
                << '\t' << example.left << '\t' << example.key << '\t'
                << example.expected << '\t' << top[0] << '\t' << top[1]
                << '\t' << restored << '\t' << elapsed.count() << '\n';
    }
  }
  // Separately measure the user's literal, unsegmented reading and the same
  // reading after committing a real prefix. No expected value is forced.
  auto first_surface = [](const converter::Segments& segments) {
    std::string value;
    for (size_t i = 0; i < segments.conversion_segments_size();) {
      const auto& segment = segments.conversion_segment(i);
      if (segment.candidates_size() == 0) break;
      const auto& candidate = segment.candidate(0);
      value.append(candidate.value);
      i += candidate.effective_converted_segment_count();
    }
    return value;
  };
  for (const auto& [whole, suffix] :
       std::array<std::pair<absl::string_view, absl::string_view>, 2>{{
           {"ふぁいるにかく", "かく"}, {"ふぁいるにかくが", "かくが"}}}) {
    for (const auto type : {ConversionRequest::CONVERSION,
                            ConversionRequest::SUGGESTION}) {
      const auto request = [type](absl::string_view key) {
        return ConversionRequestBuilder().SetKey(key).SetRequestType(type).Build();
      };
      const auto run = [&](absl::string_view key, converter::Segments* segments) {
        const auto input = request(key);
        return type == ConversionRequest::CONVERSION
                   ? ime_converter->StartConversion(input, segments)
                   : ime_converter->StartPrediction(input, segments);
      };
      converter::Segments whole_segments;
      const bool whole_ok = run(whole, &whole_segments);
      converter::Segments after_commit;
      const auto prefix = ConversionRequestBuilder()
                              .SetKey("ふぁいるに")
                              .SetRequestType(ConversionRequest::CONVERSION)
                              .Build();
      const bool prefix_ok = ime_converter->StartConversion(prefix, &after_commit);
      const std::string prefix_surface = first_surface(after_commit);
      bool suffix_ok = false;
      if (prefix_ok && prefix_surface == "ファイルに") {
        ime_converter->FinishConversion(prefix, &after_commit);
        suffix_ok = run(suffix, &after_commit);
      }
      std::cout << "context_user_phrase\t"
                << (type == ConversionRequest::CONVERSION ? "conversion"
                                                          : "suggestion")
                << '\t' << whole << '\t'
                << (whole_ok ? first_surface(whole_segments) : "")
                << '\t' << prefix_surface << '\t' << suffix << '\t'
                << (suffix_ok ? first_surface(after_commit) : "") << '\n';
    }
  }
}

TEST(FrozenPrefixTest, OnlyUsesTheProvenReadingAndSurfaceBoundary) {
  const std::vector<PathPart> aligned = {
      {"ふぁいる", "ファイル"}, {"に", "に"}, {"かく", "書く"}, {"が", "が"}};
  EXPECT_EQ(IsolateContinuation(aligned, "ふぁいるに", "ファイルに", "かくが"),
            std::optional<std::string>("書くが"));
  EXPECT_FALSE(IsolateContinuation(aligned, "ふぁいるに", "ふぁいるに", "かくが"));
  EXPECT_FALSE(IsolateContinuation(aligned, "ふぁいる", "ファイルに", "かくが"));
  EXPECT_FALSE(IsolateContinuation(aligned, "ふぁいるに", "ファイルに", "かく"));
  EXPECT_FALSE(IsolateContinuation({{"ふぁいるにかく", "ファイルに書く"}},
                                   "ふぁいるに", "ファイルに", "かく"));
}

// Evaluate a continuation hypothesis without editing a real candidate list.
TEST_F(EngineTest, CommittedPrefixContinuationComparison) {
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));
  const auto converter = engine_->GetConverter();
  struct Example {
    absl::string_view left_reading, left, suffix, expected;
  };
  constexpr std::array<Example, 17> examples = {{
      {"ふぁいるに", "ファイルに", "かくが", "書くが"},
      {"ふぁいるに", "ファイルに", "かく", "書く"},
      {"えを", "絵を", "かく", "描く"},
      {"せなかを", "背中を", "かく", "掻く"},
      {"こーとを", "コートを", "きる", "着る"},
      {"かみをはさみで", "紙をはさみで", "きる", "切る"},
      {"しゃしんをあるばむに", "写真をアルバムに", "はる", "貼る"},
      {"あたらしいてんとを", "新しいテントを", "はる", "張る"},
      {"ねこを", "猫を", "かいたい", "飼いたい"},
      {"まぐろを", "マグロを", "かいたい", "解体"},
      {"いえに", "家に", "かえる", "帰る"},
      {"でんちを", "電池を", "かえる", "替える"},
      {"どるをえんに", "ドルを円に", "かえる", "換える"},
      {"ほこりを", "ほこりを", "はらう", "払う"},
      {"りょうきんを", "料金を", "はらう", "払う"},
      {"よていは", "予定は", "きょう", ""},
      {"よていは", "予定は", "あした", ""},
  }};
  const auto request = [](absl::string_view reading) {
    config::Config cfg;
    cfg.set_history_learning_level(config::Config::NO_HISTORY);
    return ConversionRequestBuilder()
        .SetConfig(cfg)
        .SetKey(reading)
        .SetRequestType(ConversionRequest::CONVERSION)
        .Build();
  };
  for (const auto& ex : examples) {
    converter::Segments committed;
    const auto before = request(ex.left_reading);
    const bool before_ok = converter->StartConversion(before, &committed);
    const std::string prefix = Surface(TopPath(committed));
    if (!before_ok || prefix != ex.left) {
      std::cout << "frozen_prefix_skip\t" << ex.left << '\t' << ex.suffix
                << '\t' << prefix << '\n';
      continue;
    }
    converter->FinishConversion(before, &committed);
    const auto after = request(ex.suffix);
    ASSERT_TRUE(converter->StartConversion(after, &committed));
    const std::string original = Surface(TopPath(committed));
    const bool protected_list = ProtectedContinuation(committed);
    std::optional<std::string> donor;
    size_t matched_rank = 0;
    std::chrono::microseconds elapsed{};
    if (!protected_list && Util::IsScriptType(ex.left_reading, Util::HIRAGANA) &&
        Util::IsScriptType(ex.suffix, Util::HIRAGANA)) {
      std::string combined(ex.left_reading);
      combined.append(ex.suffix);
      converter::Segments whole;
      const auto start = std::chrono::steady_clock::now();
      if (converter->StartConversion(request(combined), &whole)) {
        donor = IsolateContinuation(TopPath(whole), ex.left_reading, ex.left,
                                    ex.suffix);
      }
      elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now() - start);
      if (donor && *donor != original &&
          committed.conversion_segments_size() != 0) {
        const size_t count = committed.conversion_segment(0).candidates_size();
        for (size_t rank = 1; rank < count && rank < 12; ++rank) {
          const auto path = TopPath(committed, rank);
          std::string key;
          for (const auto& part : path) key.append(part.key);
          if (key == ex.suffix && Surface(path) == *donor) {
            matched_rank = rank + 1;
            break;
          }
        }
      }
    }
    if (ex.expected.empty()) {
      EXPECT_TRUE(protected_list) << ex.suffix;
    }
    std::cout << "frozen_prefix\t" << ex.left << '\t' << ex.suffix << '\t'
              << ex.expected << '\t' << original << '\t'
              << (donor ? *donor : "") << '\t' << matched_rank << '\t'
              << protected_list << '\t' << elapsed.count() << '\n';
  }
}

// Use the shipped OSS data and DictionaryImpl, including the standard t13n
// filter. A generator-only test cannot establish that these tokens are shipped.
TEST_F(EngineTest, KatakanaEnglishDictionary) {
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));
  const auto& lexicon = engine_->GetModulesForTesting().GetDictionary();
  struct Example {
    absl::string_view key;
    absl::string_view english;
  };
  const std::array<Example, 17> examples = {{
      {"こんとろーる", "control"},
      {"こんぴゅーた", "computer"},
      {"こんぴゅーたー", "computer"},
      {"さーば", "server"},
      {"さーばー", "server"},
      {"あいす", "Ice"},
      {"ばす", "bus"},
      {"こあ", "core"},
      {"かー", "car"},
      {"ちゃっとじーぴーてぃー", "ChatGPT"},
      {"じぇみに", "Gemini"},
      {"くろーど", "Claude"},
      {"くろーどこーど", "Claude Code"},
      {"でぃーぷしーく", "DeepSeek"},
      {"ばいぶこーでぃんぐ", "vibe coding"},
      {"えむしーぴー", "MCP"},
      {"えむしーぴ", "MCP"},
  }};
  class Values : public dictionary::DictionaryInterface::Callback {
   public:
    ResultType OnToken(absl::string_view, absl::string_view,
                       dictionary::Token token) override {
      values.insert(token.value);
      return TRAVERSE_CONTINUE;
    }
    std::set<std::string> values;
  };
  for (const auto& example : examples) {
    for (bool enabled : {true, false}) {
      for (bool ascii_completion_enabled : {true, false}) {
        config::Config config;
        config.set_use_t13n_conversion(enabled);
        config.set_use_english_word_dictionary(ascii_completion_enabled);
        const auto request = ConversionRequestBuilder()
                                 .SetConfig(config)
                                 .SetKey(example.key)
                                 .Build();
        Values callback;
        lexicon.LookupExact(example.key, request.options(), &callback);
        EXPECT_EQ(callback.values.count(std::string(example.english)), enabled)
            << example.key << " ascii=" << ascii_completion_enabled;
      }
    }
  }
  // Exercise actual conversion too: English remains a candidate, below the
  // original Japanese loanword. Do not rely only on low-level dictionary lookup.
  for (bool enabled : {true, false}) {
    for (bool ascii_completion_enabled : {true, false}) {
      config::Config config;
      config.set_use_t13n_conversion(enabled);
      config.set_use_english_word_dictionary(ascii_completion_enabled);
      const auto request = ConversionRequestBuilder()
                               .SetConfig(config)
                               .SetKey("こんとろーる")
                               .Build();
      Segments segments;
      ASSERT_TRUE(engine_->GetConverter()->StartConversion(request, &segments));
      ASSERT_EQ(segments.conversion_segments_size(), 1);
      const auto& segment = segments.conversion_segment(0);
      ASSERT_GT(segment.candidates_size(), 0);
      EXPECT_EQ(segment.candidate(0).value, "コントロール");
      bool found = false;
      for (size_t i = 0; i < segment.candidates_size(); ++i) {
        found |= segment.candidate(i).value == "control";
      }
      EXPECT_EQ(found, enabled);
    }
  }
  // Confirm each reviewed supplement entry can be selected by the actual
  // converter, including compounds and the terminal-long-vowel alias.
  const std::array<Example, 6> modern_examples = {{
      {"くろーど", "Claude"},
      {"くろーどこーど", "Claude Code"},
      {"でぃーぷしーく", "DeepSeek"},
      {"ばいぶこーでぃんぐ", "vibe coding"},
      {"えむしーぴー", "MCP"},
      {"えむしーぴ", "MCP"},
  }};
  for (const auto& example : modern_examples) {
    for (bool enabled : {true, false}) {
      for (bool ascii_completion_enabled : {true, false}) {
        config::Config config;
        config.set_use_t13n_conversion(enabled);
        config.set_use_english_word_dictionary(ascii_completion_enabled);
        const auto request = ConversionRequestBuilder()
                                 .SetConfig(config)
                                 .SetKey(example.key)
                                 .Build();
        Segments segments;
        ASSERT_TRUE(engine_->GetConverter()->StartConversion(request, &segments))
            << example.key;
        bool found = false;
        for (int segment_index = 0;
             segment_index < segments.conversion_segments_size();
             ++segment_index) {
          const auto& segment = segments.conversion_segment(segment_index);
          for (int candidate_index = 0;
               candidate_index < segment.candidates_size(); ++candidate_index) {
            found |= segment.candidate(candidate_index).value == example.english;
          }
        }
        EXPECT_EQ(found, enabled)
            << example.key << " ascii=" << ascii_completion_enabled;
      }
    }
  }
}

// Tests the interaction with DataLoader for successful Engine
// reload event.
TEST_F(EngineTest, DataLoadSuccessfulScenarioTest) {
  EngineReloadResponse response;

  // The engine is not updated yet.
  EXPECT_NE(engine_->GetDataVersion(), mock_version_);

  // The engine is updated with the request.
  EXPECT_TRUE(engine_->SendEngineReloadRequest(mock_request_));
  EXPECT_TRUE(engine_->MaybeReloadEngine(&response));
  EXPECT_EQ(engine_->GetDataVersion(), mock_version_);

  // The engine is not updated with the same request.
  EXPECT_FALSE(engine_->SendEngineReloadRequest(mock_request_));
  EXPECT_FALSE(engine_->MaybeReloadEngine(&response));
  EXPECT_EQ(engine_->GetDataVersion(), mock_version_);
}

// Tests situations to handle multiple new requests.
TEST_F(EngineTest, DataUpdateSuccessfulScenarioTest) {
  EngineReloadResponse response;

  // Send a request, and update the engine.
  EXPECT_TRUE(engine_->SendEngineReloadRequest(mock_request_));
  EXPECT_TRUE(engine_->MaybeReloadEngine(&response));
  EXPECT_EQ(engine_->GetDataVersion(), mock_version_);

  // Send another request, and update the engine again.
  EXPECT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  EXPECT_TRUE(engine_->MaybeReloadEngine(&response));
  EXPECT_EQ(engine_->GetDataVersion(), oss_version_);
}

// Tests the interaction with DataLoader in the situation where
// requested data is broken.
TEST_F(EngineTest, ReloadInvalidDataTest) {
  EXPECT_TRUE(engine_->SendEngineReloadRequest(invalid_path_request_));

  // The new request is performed, but it returns invalid data.
  EngineReloadResponse response;
  EXPECT_FALSE(engine_->MaybeReloadEngine(&response));

  // Sends the same request again, but the request is already marked as
  // unregistered.
  EXPECT_FALSE(engine_->SendEngineReloadRequest(invalid_path_request_));
  EXPECT_FALSE(engine_->MaybeReloadEngine(&response));
}

// Tests the rollback scenario
TEST_F(EngineTest, RollbackDataTest) {
  // Sends multiple requests three times.
  EXPECT_TRUE(engine_->SendEngineReloadRequest(mock_request_));
  EXPECT_TRUE(engine_->SendEngineReloadRequest(invalid_path_request_));
  EXPECT_TRUE(engine_->SendEngineReloadRequest(invalid_data_request_));

  // The last two requests are invalid. The first request is immediately used as
  // a fallback.
  EngineReloadResponse response;
  EXPECT_TRUE(engine_->MaybeReloadEngine(&response));
  EXPECT_EQ(response.request().file_path(), mock_request_.file_path());

  // DataVersion comes from the first request (i.e. mock_request_).
  EXPECT_EQ(engine_->GetDataVersion(), mock_version_);
}
}  // namespace engine
}  // namespace mozc
