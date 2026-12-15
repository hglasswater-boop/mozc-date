#include "engine/context_ai_conversion.h"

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
