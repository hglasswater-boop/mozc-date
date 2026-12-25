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

#include <algorithm>
#include <iostream>
#include <memory>
#include <array>
#include <set>
#include <string>
#include <utility>

#include "absl/log/check.h"
#include "absl/strings/string_view.h"
#include "data_manager/data_manager.h"
#include "data_manager/testing/mock_data_manager.h"
#include "dictionary/dictionary_interface.h"
#include "dictionary/dictionary_token.h"
#include "converter/converter_interface.h"
#include "converter/segments.h"
#include "converter/attribute.h"
#include "engine/context_ai_conversion.h"
#include "engine/modules.h"
#include "engine/supplemental_model_interface.h"
#include "protocol/engine_builder.pb.h"
#include "protocol/config.pb.h"
#include "protocol/user_dictionary_storage.pb.h"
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
}  // namespace

class EngineTest : public testing::TestWithTempUserProfile {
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

// Missing exact readings must enter the base candidate set without AI.
TEST_F(EngineTest, DateTimeVocabularyConversion) {
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));

  struct Example {
    absl::string_view reading;
    absl::string_view expected;
  };
  constexpr std::array<Example, 3> kExamples = {{
      {"じふんびょう", "時分秒"},
      {"ねんがっぴ", "年月日"},
      {"じこくひょう", "時刻表"},
  }};
  for (const auto& example : kExamples) {
    SCOPED_TRACE(example.reading);
    config::Config config;
    const auto request =
        ConversionRequestBuilder().SetConfig(config).SetKey(example.reading)
            .Build();
    Segments segments;
    ASSERT_TRUE(engine_->GetConverter()->StartConversion(request, &segments));
    std::string first;
    for (size_t i = 0; i < segments.conversion_segments_size(); ++i) {
      const auto& segment = segments.conversion_segment(i);
      ASSERT_GT(segment.candidates_size(), 0);
      first += segment.candidate(0).value;
    }
    EXPECT_EQ(first, example.expected);
  }
}

// Replay against the real OSS dictionary in CI. The TSV is synthetic test
// data; never emit live IME input or surrounding text from production.
TEST_F(EngineTest, ContextAiWholeInputCandidateTrace) {
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));
  struct Example {
    const char* id;
    const char* reading;
    const char* committed;
    const char* expected;
  };
  constexpr Example kExamples[] = {
      {"house", "いえをたてる", "", "家を建てる"},
      {"flag", "はたをたてる", "", "旗を立てる"},
      {"plan", "けいかくをたてる", "", "計画を立てる"},
      {"drawing", "えをかく", "", "絵を描く"},
      {"scratch", "せなかをかく", "", "背中を掻く"},
      {"brake", "ぶれーきがきく", "", "ブレーキが効く"},
      {"house_committed", "たてる", "家を", "建てる"},
      {"file", "ふぁいるにかくが", "", "ファイルに書くが"},
      {"date", "きょう", "会議は", ""},
  };
  for (const auto& example : kExamples) {
    SCOPED_TRACE(example.id);
    const auto request = ConversionRequestBuilder().SetKey(example.reading)
                             .Build();
    Segments segments;
    ASSERT_TRUE(engine_->GetConverter()->StartConversion(request, &segments));
    std::string top;
    std::string prefix;
    for (size_t i = 0; i < segments.conversion_segments_size(); ++i) {
      const auto& segment = segments.conversion_segment(i);
      ASSERT_GT(segment.candidates_size(), 0);
      if (i + 1 < segments.conversion_segments_size()) {
        prefix += segment.candidate(0).value;
      }
      top += segment.candidate(0).value;
    }
    const auto input = BuildContextAiConversion(segments, example.committed);
    std::cout << "CONTEXT_AI_V2\t" << example.id << '\t' << example.expected
              << '\t' << top << '\t' << segments.conversion_segments_size();
    if (input) {
      std::cout << '\t' << prefix << '\t' << input->left << '\t'
                << input->reading;
      for (const auto& candidate : input->words) {
        std::cout << '\t' << candidate;
      }
    }
    std::cout << '\n';
    if (std::string(example.id) == "date") EXPECT_FALSE(input);
  }
}

// Exercise the real OSS candidate generation, including a user dictionary
// entry that remains an alternative in the earlier segment.
TEST_F(EngineTest, ContextAiUnrelatedUserDictionaryAlternative) {
  using A = converter::Attribute;
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));

  user_dictionary::UserDictionaryStorage storage;
  auto* entries = storage.add_dictionaries();
  auto* entry = entries->add_entries();
  entry->set_key("いえ");
  entry->set_value("伊江");
  entry->set_pos(user_dictionary::UserDictionary::NOUN);
  auto& dictionary = engine_->GetModulesForTesting().GetUserDictionary();
  dictionary.WaitForReloader();
  ASSERT_TRUE(dictionary.Load(storage));

  Segments segments;
  const auto request =
      ConversionRequestBuilder().SetKey("いえをたてる").Build();
  ASSERT_TRUE(engine_->GetConverter()->StartConversion(request, &segments));
  ASSERT_EQ(segments.conversion_segments_size(), 2);
  ASSERT_GT(segments.conversion_segment(0).candidates_size(), 0);
  ASSERT_TRUE(segments.conversion_segment(0).candidate(0).attributes &
              A::USER_DICTIONARY);
  EXPECT_FALSE(BuildLiveContextAiConversion(segments, ""));

  // The production user dictionary's cost penalty scales with its size.
  // With these additional ordinary entries the explicit reading still
  // exists, but no longer outranks the system's selected first candidate.
  struct Term {
    const char* key;
    const char* value;
  };
  constexpr Term kOtherWords[] = {
      {"はた", "畑"}, {"え", "餌"}, {"かみ", "神"}, {"はし", "箸"},
      {"あめ", "飴"}, {"き", "木"}, {"きょう", "京"}, {"かげ", "影"},
      {"せなか", "瀬中"}, {"ぶんしょう", "文翔"}, {"こうぎ", "抗議"},
      {"かぎ", "鍵"}, {"ふぁいる", "ファイル"}, {"やま", "山"},
      {"けいかく", "計画"}, {"てがみ", "手紙"},
  };
  for (const auto& term : kOtherWords) {
    auto* extra = entries->add_entries();
    extra->set_key(term.key);
    extra->set_value(term.value);
    extra->set_pos(user_dictionary::UserDictionary::NOUN);
  }
  ASSERT_TRUE(dictionary.Load(storage));
  segments.Clear();
  ASSERT_TRUE(engine_->GetConverter()->StartConversion(request, &segments));
  ASSERT_EQ(segments.conversion_segments_size(), 2);
  const auto& earlier = segments.conversion_segment(0);
  ASSERT_GE(earlier.candidates_size(), 2);
  EXPECT_EQ(earlier.candidate(0).value, "家を");
  bool has_personalized_alternative = false;
  for (size_t i = 1; i < earlier.candidates_size(); ++i) {
    has_personalized_alternative |=
        (earlier.candidate(i).attributes & A::USER_DICTIONARY) != 0;
  }
  ASSERT_TRUE(has_personalized_alternative);
  const auto input = BuildLiveContextAiConversion(segments, "");
  ASSERT_TRUE(input);
  EXPECT_EQ(input->target_segment, 1);
  EXPECT_EQ(input->left, "家を");
  EXPECT_EQ(input->reading, "たてる");
  EXPECT_EQ(input->words.front(), "立てる");
  EXPECT_NE(std::find(input->words.begin(), input->words.end(), "建てる"),
            input->words.end());
}

// Train the earlier segment alone in this test's temporary user profile.
// The actual history rewriter chooses that value before the AI builder.
TEST_F(EngineTest, ContextAiEarlierHistoryChoiceRemainsAvailable) {
  using A = converter::Attribute;
  EngineReloadResponse response;
  ASSERT_TRUE(engine_->SendEngineReloadRequest(oss_request_));
  ASSERT_TRUE(engine_->MaybeReloadEngine(&response));
  auto converter = engine_->GetConverter();
  const auto prefix =
      ConversionRequestBuilder().SetKey("かみを").Build();
  for (int repeat = 0; repeat < 4; ++repeat) {
    Segments training;
    ASSERT_TRUE(converter->StartConversion(prefix, &training));
    ASSERT_EQ(training.conversion_segments_size(), 1);
    const auto& segment = training.conversion_segment(0);
    int selected = -1;
    for (int j = 0; j < segment.candidates_size(); ++j) {
      if (segment.candidate(j).value == "髪を") {
        selected = j;
        break;
      }
    }
    ASSERT_GE(selected, 0);
    ASSERT_TRUE(converter->CommitSegmentValue(&training, 0, selected));
    converter->FinishConversion(prefix, &training);
  }

  Segments segments;
  const auto request =
      ConversionRequestBuilder().SetKey("かみをきる").Build();
  ASSERT_TRUE(converter->StartConversion(request, &segments));
  ASSERT_EQ(segments.conversion_segments_size(), 2);
  const auto& earlier = segments.conversion_segment(0);
  ASSERT_GT(earlier.candidates_size(), 0);
  EXPECT_EQ(earlier.candidate(0).value, "髪を");
  ASSERT_TRUE(earlier.candidate(0).attributes & A::USER_SEGMENT_HISTORY_REWRITER);
  const auto input = BuildLiveContextAiConversion(segments, "");
  ASSERT_TRUE(input);
  EXPECT_EQ(input->target_segment, 1);
  EXPECT_EQ(input->left, "髪を");
  EXPECT_EQ(input->reading, "きる");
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
