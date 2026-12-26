// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Card.h"

#include <gtest/gtest.h>

using namespace Nocti;

namespace {

const std::string Sample = R"(<!-- SPDX-License-Identifier: CC0-1.0 -->
# Lumen

The agent card of Lumen.

- **Account:** Lumen, run by nocti
  ([example/bots](https://github.com/example/bots), C++).
- **Owner:** sam.
- **Main persona:** Lumen,
  a model in Claude Code.
- **Others:** none.
- **What it does:** reads and answers.
- **What it may not:** merge.
- **How to reach it:** a mention.

## Response time

| field | Lumen |
| --- | --- |
)";

} // namespace

TEST(NoctiCard, TheFirstSixLinesWithTheirWrappedLinesJoined)
{
    EXPECT_EQ(Card::introduction(Sample),
              "The agent card of Lumen.\n"
              "- **Account:** Lumen, run by nocti "
              "([example/bots](https://github.com/example/bots), C++).\n"
              "- **Owner:** sam.\n"
              "- **Main persona:** Lumen, a model in Claude Code.\n"
              "- **Others:** none.\n"
              "- **What it does:** reads and answers.");
}

TEST(NoctiCard, TheLinkComesFirstWhenTheLinesDoNotShowIt)
{
    const std::string card =
        "# Lumen\n\nA bot.\n\n1. one\n2. two\n3. three\n4. four\n5. five\n6. six\n\n"
        "Code: <https://example.org/bots>\n";
    EXPECT_EQ(Card::introduction(card), "https://example.org/bots\nA bot.\n1. one\n2. two\n3. three\n4. four\n5. five");
    EXPECT_EQ(Card::introduction("# Lumen\n\nA bot with no link.\n"), "A bot with no link.");
    EXPECT_EQ(Card::introduction("# Lumen only\n\n## And headings\n"), "");
}

TEST(NoctiCard, ItFitsTheLimitInWholeLines)
{
    const std::string card = "A first line.\n\n" + std::string(100, 'x') + "\n";
    EXPECT_EQ(Card::introduction(card, 50), "A first line.");
    EXPECT_EQ(Card::introduction("é" + std::string(60, 'y'), 1), "") << "never half a letter";
    EXPECT_LE(Card::introduction(std::string(3000, 'z')).size(), 2000u);
}

TEST(NoctiCard, AnAskIntroduceIsItsFirstLinePastTheMentions)
{
    EXPECT_TRUE(Card::asksIntroduce("[ask] introduce"));
    EXPECT_TRUE(Card::asksIntroduce("<@900> [ask] introduce\nWho are you?"));
    EXPECT_TRUE(Card::asksIntroduce("<@&800>  <@!900>\n[ASK]  Introduce  "));
    EXPECT_FALSE(Card::asksIntroduce("[ask] introduce yourself and the team"));
    EXPECT_FALSE(Card::asksIntroduce("<@900> please [ask] introduce"));
    EXPECT_FALSE(Card::asksIntroduce("[answer] introduce"));
    EXPECT_FALSE(Card::asksIntroduce("<@900> hello\n[ask] introduce"));
    EXPECT_FALSE(Card::asksIntroduce("<@900"));
}

TEST(NoctiCard, DraftFooterEncodesAndParsesRoutingMetadata)
{
    const std::string plain =
        Card::draftFooter("Nocti · nothing goes out without your check mark", Card::DraftRoute{50, 0, false});
    EXPECT_EQ(plain, "Nocti · nothing goes out without your check mark · draft:ch=50");
    const auto parsedPlain = Card::parseDraftFooter(plain);
    ASSERT_TRUE(parsedPlain.has_value());
    EXPECT_EQ(parsedPlain->channel, 50u);
    EXPECT_EQ(parsedPlain->replyTo, 0u);
    EXPECT_FALSE(parsedPlain->hasFiles);

    const std::string withReply =
        Card::draftFooter("Aster · nothing goes out without your check mark", Card::DraftRoute{50, 10001, false});
    EXPECT_EQ(withReply, "Aster · nothing goes out without your check mark · draft:ch=50,reply=10001");
    const auto parsedReply = Card::parseDraftFooter(withReply);
    ASSERT_TRUE(parsedReply.has_value());
    EXPECT_EQ(parsedReply->channel, 50u);
    EXPECT_EQ(parsedReply->replyTo, 10001u);
    EXPECT_FALSE(parsedReply->hasFiles);

    const std::string withFiles = Card::draftFooter("", Card::DraftRoute{50, 10001, true});
    EXPECT_EQ(withFiles, "draft:ch=50,reply=10001,files=1");
    const auto parsedFiles = Card::parseDraftFooter(withFiles);
    ASSERT_TRUE(parsedFiles.has_value());
    EXPECT_EQ(parsedFiles->channel, 50u);
    EXPECT_EQ(parsedFiles->replyTo, 10001u);
    EXPECT_TRUE(parsedFiles->hasFiles);
}

TEST(NoctiCard, DraftFooterRejectsMalformedTags)
{
    for (const char* bad : {
             "",
             "Nocti · nothing goes out without your check mark",
             "Nocti · draft:",
             "Nocti · draft:ch=0",
             "Nocti · draft:ch=abc",
             "Nocti · draft:reply=10001",
             "Nocti · draft:ch=50,reply=0",
             "Nocti · draft:ch=50,reply=nope",
             "Nocti · draft:ch=50,ch=60",
             "Nocti · draft:ch=50,reply=1,reply=2",
             "Nocti · draft:ch=50,files=2",
             "Nocti · draft:ch=50,files=1,files=0",
             "Nocti · draft:ch=50,extra=1",
             "Nocti · draft:ch=50,",
             "Nocti · draft:ch=50,reply=",
             "Nocti · draft:=50",
             "Nocti draft:ch=50",
         }) {
        EXPECT_FALSE(Card::parseDraftFooter(bad).has_value()) << "must reject: " << bad;
    }
}

TEST(NoctiCard, DraftFooterTruncatesLongUtf8PrefixWithinDiscordLimit)
{
    // 1200 two-byte UTF-8 characters ("é") = 2400 bytes, exceeding Discord's 2048-byte footer limit.
    std::string longPrefix;
    for (int i = 0; i < 1200; ++i)
        longPrefix += "\xC3\xA9";
    const Card::DraftRoute route{50, 10001, true};
    const std::string footer = Card::draftFooter(longPrefix, route);
    EXPECT_LE(footer.size(), 2048u);
    const auto parsed = Card::parseDraftFooter(footer);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->channel, 50u);
    EXPECT_EQ(parsed->replyTo, 10001u);
    EXPECT_TRUE(parsed->hasFiles);
    // Ensure truncation did not leave a dangling UTF-8 lead byte before " · draft:".
    const auto sep = footer.rfind(" · draft:");
    ASSERT_NE(sep, std::string::npos);
    EXPECT_EQ(sep % 2, 0u) << "each 'é' is 2 bytes; UTF-8 boundary must stay intact";
}
