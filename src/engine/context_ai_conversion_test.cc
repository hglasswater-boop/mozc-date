#include "engine/context_ai_conversion.h"

#include <cstdint>
#include <string>
#include <vector>

#include "absl/strings/string_view.h"
#include "converter/attribute.h"
#include "converter/segments.h"
#include "testing/gunit.h"

namespace mozc::engine {
namespace {

converter::Segment* AddSegment(absl::string_view key,
                               const std::vector<std::string>& words,
                               converter::Segments& segments) {
  auto* segment = segments.add_segment();
  segment->set_key(key);
  for (const std::string& word : words) {
    auto* candidate = segment->add_candidate();
    candidate->key = std::string(key);
    candidate->value = word;
  }
  return segment;
}

TEST(ContextAiConversionTest, WaitDurationHonorsSettingAndBounds) {
  EXPECT_EQ(ContextAiWaitDuration(150).count(), 150);
  EXPECT_EQ(ContextAiWaitDuration(700).count(), 700);
  EXPECT_EQ(ContextAiWaitDuration(-1).count(), 50);
  EXPECT_EQ(ContextAiWaitDuration(0).count(), 50);
  EXPECT_EQ(ContextAiWaitDuration(1001).count(), 1000);
}

TEST(ContextAiConversionTest, IncludesEarlierSegmentsInUncommittedContext) {
  for (const auto& value : {"家を", "旗を"}) {
    converter::Segments segments;
    auto* first = AddSegment("いえを", {value}, segments);
    auto* last = AddSegment("たてる", {"立てる", "建てる"}, segments);
    last->mutable_candidate(1)->key = "べつ";
    last->add_candidate()->key = "たてる";
    last->mutable_candidate(2)->value = "建てる";

    const auto input = BuildContextAiConversion(segments, "次は、");
    ASSERT_TRUE(input);
    EXPECT_EQ(input->target_segment, 1);
    EXPECT_EQ(input->left, std::string("次は、") + value);
    EXPECT_EQ(input->reading, "たてる");
    EXPECT_EQ(input->words, (std::vector<std::string>{"立てる", "建てる"}));
    EXPECT_EQ(input->indices, (std::vector<int>{0, 2}));
    EXPECT_EQ(first->candidate(0).value, value);
    EXPECT_EQ(last->candidate(0).value, "立てる");
  }
}

TEST(ContextAiConversionTest, SupportsEmptyCommittedTextOnlyWithEarlierSegment) {
  converter::Segments segments;
  AddSegment("たてる", {"立てる", "建てる"}, segments);
  EXPECT_FALSE(BuildContextAiConversion(segments, ""));
  ASSERT_TRUE(BuildContextAiConversion(segments, "家を"));

  segments.Clear();
  AddSegment("いえを", {"家を"}, segments);
  AddSegment("たてる", {"立てる", "建てる"}, segments);
  const auto input = BuildContextAiConversion(segments, "");
  ASSERT_TRUE(input);
  EXPECT_EQ(input->left, "家を");
}

TEST(ContextAiConversionTest, KeepsDatesAndExplicitUserChoicesProtected) {
  converter::Segments segments;
  auto* earlier = AddSegment("きょうは", {"今日は", "記号"}, segments);
  auto* target = AddSegment("たてる", {"立てる", "建てる"}, segments);
  ASSERT_TRUE(BuildContextAiConversion(segments, ""));
  auto* alternate = earlier->mutable_candidate(1);
  alternate->category = converter::Candidate::OTHER;
  alternate->attributes = converter::Attribute::NO_LEARNING |
                          converter::Attribute::NO_VARIANTS_EXPANSION;
  EXPECT_FALSE(BuildContextAiConversion(segments, ""));
  alternate->attributes = 0;
  target->mutable_candidate(1)->attributes =
      converter::Attribute::USER_DICTIONARY;
  EXPECT_FALSE(BuildContextAiConversion(segments, ""));
  target->mutable_candidate(1)->attributes = 0;
  target->set_segment_type(converter::Segment::FIXED_VALUE);
  EXPECT_FALSE(BuildContextAiConversion(segments, ""));
}

TEST(ContextAiConversionTest, EarlierAlternativeLearningDoesNotBlockTarget) {
  constexpr uint32_t kPersonalized[] = {
      converter::Attribute::USER_DICTIONARY,
      converter::Attribute::USER_HISTORY_PREDICTION,
      converter::Attribute::USER_SEGMENT_HISTORY_REWRITER,
      converter::Attribute::USER_DICTIONARY |
          converter::Attribute::USER_HISTORY_PREDICTION,
  };
  for (uint32_t attribute : kPersonalized) {
    SCOPED_TRACE(attribute);
    converter::Segments segments;
    auto* earlier = AddSegment("いえを", {"家を", "井江を"}, segments);
    auto* target = AddSegment("たてる", {"立てる", "建てる"}, segments);
    earlier->mutable_candidate(1)->attributes = attribute;

    const auto input = BuildLiveContextAiConversion(segments, "明日は");
    ASSERT_TRUE(input);
    EXPECT_EQ(input->target_segment, 1);
    EXPECT_EQ(input->left, "明日は家を");
    EXPECT_EQ(input->words, (std::vector<std::string>{"立てる", "建てる"}));
    EXPECT_EQ(input->indices, (std::vector<int>{0, 1}));
    EXPECT_EQ(earlier->candidate(0).value, "家を");
    EXPECT_EQ(earlier->candidate(1).value, "井江を");
    EXPECT_EQ(earlier->candidate(1).attributes, attribute);
    EXPECT_EQ(earlier->key(), "いえを");
    EXPECT_EQ(target->candidate(0).value, "立てる");
    EXPECT_EQ(target->candidate(1).value, "建てる");

    // An automatically learned earlier first choice is frozen in place.
    // Other personalized first choices and all target protection remain.
    earlier->mutable_candidate(0)->attributes = attribute;
    if (attribute == converter::Attribute::USER_SEGMENT_HISTORY_REWRITER) {
      EXPECT_TRUE(BuildLiveContextAiConversion(segments, "明日は"));
    } else {
      EXPECT_FALSE(BuildLiveContextAiConversion(segments, "明日は"));
    }
    earlier->mutable_candidate(0)->attributes = 0;
    for (int index : {0, 1}) {
      target->mutable_candidate(index)->attributes = attribute;
      EXPECT_FALSE(BuildLiveContextAiConversion(segments, "明日は"));
      target->mutable_candidate(index)->attributes = 0;
    }
  }
}

TEST(ContextAiConversionTest, EarlierLearnedFirstChoiceIsFrozen) {
  using A = converter::Attribute;
  converter::Segments segments;
  auto* earlier = AddSegment("かみを", {"髪を", "紙を"}, segments);
  auto* target = AddSegment("きる", {"着る", "切る"}, segments);
  earlier->mutable_candidate(0)->attributes = A::USER_SEGMENT_HISTORY_REWRITER;

  const auto input = BuildLiveContextAiConversion(segments, "");
  ASSERT_TRUE(input);
  EXPECT_EQ(input->target_segment, 1);
  EXPECT_EQ(input->left, "髪を");
  EXPECT_EQ(input->reading, "きる");
  EXPECT_EQ(input->words, (std::vector<std::string>{"着る", "切る"}));
  EXPECT_EQ(input->indices, (std::vector<int>{0, 1}));

  // Apply a selected result exactly as EngineConverter does. Only the target
  // moves; the learned choice, other candidates, and boundary remain frozen.
  segments.mutable_conversion_segment(input->target_segment)
      ->move_candidate(input->indices[1], 0);
  EXPECT_EQ(segments.conversion_segments_size(), 2);
  EXPECT_EQ(earlier->key(), "かみを");
  EXPECT_EQ(earlier->candidate(0).value, "髪を");
  EXPECT_EQ(earlier->candidate(0).attributes, A::USER_SEGMENT_HISTORY_REWRITER);
  EXPECT_EQ(earlier->candidate(1).value, "紙を");
  EXPECT_EQ(target->candidate(0).value, "切る");

  for (uint32_t attribute : {A::USER_DICTIONARY, A::USER_HISTORY_PREDICTION,
                             A::NO_MODIFICATION, A::COMMAND_CANDIDATE,
                             A::RERANKED}) {
    earlier->mutable_candidate(0)->attributes =
        A::USER_SEGMENT_HISTORY_REWRITER | attribute;
    EXPECT_FALSE(BuildLiveContextAiConversion(segments, ""));
  }
}

TEST(ContextAiConversionTest, ProtectsEarlierSpecialCandidatesAtEveryRank) {
  constexpr uint32_t kSpecial[] = {
      converter::Attribute::COMMAND_CANDIDATE,
      converter::Attribute::NO_MODIFICATION,
      converter::Attribute::RERANKED,
  };
  for (uint32_t attribute : kSpecial) {
    SCOPED_TRACE(attribute);
    converter::Segments segments;
    auto* earlier = AddSegment("いえを", {"家を", "井江を"}, segments);
    AddSegment("たてる", {"立てる", "建てる"}, segments);
    earlier->mutable_candidate(1)->attributes =
        attribute | converter::Attribute::USER_DICTIONARY;
    EXPECT_FALSE(BuildLiveContextAiConversion(segments, ""));
  }
}

TEST(ContextAiConversionTest, LiveMatchUsesOriginalIndexAndEarlierSegment) {
  converter::Segments segments;
  AddSegment("ふぁいるに", {"ファイルに"}, segments);
  auto* target = AddSegment("かくが", {"核が", "角が", "各が", "格が", "殻が",
                                      "かくが", "カクが", "書くが", "描くが"},
                            segments);
  const auto live = BuildLiveContextAiConversion(segments, "");
  ASSERT_TRUE(live);
  EXPECT_EQ(live->left, "ファイルに");
  EXPECT_EQ(live->words, (std::vector<std::string>{"核が", "角が", "各が", "書くが"}));
  EXPECT_EQ(live->indices, (std::vector<int>{0, 1, 2, 7}));
  EXPECT_EQ(target->candidate(0).value, "核が");
  target->mutable_candidate(7)->attributes = converter::Attribute::USER_DICTIONARY;
  EXPECT_FALSE(BuildLiveContextAiConversion(segments, ""));
}

TEST(ContextAiConversionTest, LiveSlotRequiresUsefulExactAlternative) {
  converter::Segments segments;
  auto* target = AddSegment("たつ", {"立つ", "経つ", "たつ", "立つ", "龍",
                                    "建つ", "断つ"}, segments);
  target->mutable_candidate(5)->key = "べつ";
  const auto live = BuildLiveContextAiConversion(segments, "悪習を");
  ASSERT_TRUE(live);
  EXPECT_EQ(live->indices, (std::vector<int>{0, 1, 2, 6}));
  target->mutable_candidate(2)->value = "絶つ";
  const auto plain = BuildLiveContextAiConversion(segments, "悪習を");
  ASSERT_TRUE(plain);
  EXPECT_EQ(plain->indices, (std::vector<int>{0, 1, 2}));
}

TEST(ContextAiConversionTest, BoundsContextCandidatesAndSegments) {
  converter::Segments segments;
  for (int i = 0; i < 3; ++i) {
    AddSegment("まえに", {"前に"}, segments);
  }
  auto* target =
      AddSegment("たてる", std::vector<std::string>(16, "立てる"), segments);
  const auto input = BuildContextAiConversion(segments, "");
  ASSERT_TRUE(input);
  EXPECT_EQ(input->words.size(), 12);
  EXPECT_EQ(input->indices.back(), 11);
  const auto live = BuildLiveContextAiConversion(segments, "");
  ASSERT_TRUE(live);
  EXPECT_EQ(live->indices, (std::vector<int>{0, 1, 2}));
  EXPECT_EQ(target->candidates_size(), 16);
  EXPECT_FALSE(BuildContextAiConversion(segments, "", 1));
  EXPECT_FALSE(BuildContextAiConversion(segments, "", 13));
  EXPECT_FALSE(BuildContextAiConversion(segments, std::string(576, 'a')));
  target->mutable_candidate(0)->attributes =
      converter::Attribute::PARTIALLY_KEY_CONSUMED;
  EXPECT_FALSE(BuildContextAiConversion(segments, "家を"));
  target->mutable_candidate(0)->attributes = 0;
  AddSegment("つづき", {"続き"}, segments);
  EXPECT_FALSE(BuildContextAiConversion(segments, ""));
}

}  // namespace
}  // namespace mozc::engine
