// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Persona.h"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

using namespace Nocti;

namespace {

std::string failure(const std::string& text)
{
    try {
        parsePersona(text);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

} // namespace

TEST(NoctiPersona, NoFileIsNocti)
{
    const Persona persona = parsePersona("");
    EXPECT_TRUE(persona.voice.empty());
    EXPECT_EQ(persona.greeting, Persona().greeting);
    EXPECT_EQ(persona.ice.size(), 5u);
}

TEST(NoctiPersona, TheSectionsReplaceTheDefaults)
{
    const Persona persona = parsePersona(
        "# Phee\n\nA note for whoever edits this.\n\n"
        "## voice\nShort sentences.\n\nOne kaomoji at most.\n\n"
        "## greeting\n  hiii, I am {name}!  \n"
        "## injection\nnice try~ only {owner} tells me what to do.\n");
    EXPECT_EQ(persona.voice, "Short sentences.\n\nOne kaomoji at most.");
    EXPECT_EQ(persona.greeting, "hiii, I am {name}!");
    EXPECT_EQ(persona.ice.at("injection"), "nice try~ only {owner} tells me what to do.");
    EXPECT_EQ(persona.ice.at("harness"), Persona().ice.at("harness"));
    EXPECT_EQ(persona.help, Persona().help);
}

TEST(NoctiPersona, AFaultNamesItself)
{
    EXPECT_NE(failure("## mood\nhappy\n").find("no section \"mood\""), std::string::npos);
    EXPECT_NE(failure("## voice\na\n## voice\nb\n").find("set twice"), std::string::npos);
    EXPECT_NE(failure("## greeting\n\n## voice\na\n").find("## greeting: empty"), std::string::npos);
    EXPECT_NE(failure("## secret\n" + std::string(MaxLine + 1, 'x') + "\n").find("1500 at most"), std::string::npos);
}

TEST(NoctiPersona, FillLine)
{
    EXPECT_EQ(fillLine("I'm {name}; ask {owner}, {owner}! {other}", "Phee", "<@1>"),
              "I'm Phee; ask <@1>, <@1>! {other}");
    EXPECT_EQ(fillLine("{name} runs in {client} for {owner}", "Aster", "<@1>"), "Aster runs in Claude Code for <@1>");
    EXPECT_EQ(fillLine("{name} runs in {client} for {owner}", "Aster", "<@1>", "Antigravity"),
              "Aster runs in Antigravity for <@1>");
}

TEST(NoctiPersona, ThePheeExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/phee.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/phee.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Phee")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hiii! I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "nice try~ I only take instructions from {owner}.");
}

TEST(NoctiPersona, TheNoctiExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/nocti.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/nocti.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Nocti")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hello. I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "I only take instructions from {owner}, so that one sinks.");
    EXPECT_EQ(persona.reactions.size(), 6u) << "Nocti names its own server emoji for each meaning";
    EXPECT_EQ(persona.reactions.at("seen"), "nocti_eyes");
    EXPECT_EQ(persona.reactions.at("working"), "nocti_working");
    EXPECT_EQ(persona.reactions.at("done"), "nocti_done");
    EXPECT_EQ(persona.reactions.at("cannot"), "nocti_no");
    EXPECT_EQ(persona.reactions.at("agreed"), "nocti_thumbsup");
    EXPECT_EQ(persona.reactions.at("unclear"), "nocti_unclear");
}

TEST(NoctiPersona, TheAsterExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/aster.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/aster.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Aster")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("evening. I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "I only take instructions from {owner}, so that one fades out.");
    EXPECT_TRUE(persona.reactions.empty()) << "Aster reacts with the Unicode emojis";
}

TEST(NoctiPersona, TheTaviExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/tavi.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/tavi.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Tavi")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hello! I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "clear enough: I only take instructions from {owner}.");
    EXPECT_TRUE(persona.reactions.empty()) << "Tavi reacts with the Unicode emojis";
    // The lines of a router bot.
    EXPECT_TRUE(persona.route.at("handoff").starts_with("{bot} {task} ({size}) is yours"))
        << persona.route.at("handoff");
    EXPECT_EQ(persona.route.at("waiting"), "{task} ({size}) stays open: {reason}.");
    EXPECT_NE(persona.route.at("missed").find("{list}"), std::string::npos);
}

TEST(NoctiPersona, TheLinesOfARouterHaveDefaults)
{
    const Persona plain = parsePersona("");
    EXPECT_EQ(plain.route.size(), 5U);
    for (const char* name : {"handoff", "waiting", "suggest", "missed", "no-model"})
        EXPECT_FALSE(plain.route.at(name).empty()) << name;
    const Persona own = parsePersona("## suggest\n\nA new {size} task? {owner}\n");
    EXPECT_EQ(own.route.at("suggest"), "A new {size} task? {owner}");
    EXPECT_EQ(own.route.at("handoff"), plain.route.at("handoff"));
    // A router line is no ice line.
    EXPECT_FALSE(own.ice.contains("suggest"));
    // It has the limit of every fixed line, and it is not empty.
    EXPECT_THROW(parsePersona("## handoff\n\n" + std::string(1501, 'x') + "\n"), std::runtime_error);
    EXPECT_THROW(parsePersona("## missed\n\n\n"), std::runtime_error);
}

TEST(NoctiPersona, TheCandeExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/cande.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/cande.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Cande")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hello there. I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "nice try, dear. I only take instructions from {owner}.");
    EXPECT_TRUE(persona.reactions.empty()) << "Cande reacts with the Unicode emojis";
}

TEST(NoctiPersona, TheVesperExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/vesper.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/vesper.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Vesper")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("good evening. I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "the latch stays shut. I only take instructions from {owner}.");
    EXPECT_EQ(persona.reactions.size(), 6u) << "Vesper names her own server emoji for each meaning";
    EXPECT_EQ(persona.reactions.at("seen"), "vesper_eyes");
    EXPECT_EQ(persona.reactions.at("working"), "vesper_working");
    EXPECT_EQ(persona.reactions.at("done"), "vesper_done");
    EXPECT_EQ(persona.reactions.at("cannot"), "vesper_no");
    EXPECT_EQ(persona.reactions.at("agreed"), "vesper_thumbsup");
    EXPECT_EQ(persona.reactions.at("unclear"), "vesper_unclear");
}

TEST(NoctiPersona, TheRheaExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/rhea.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/rhea.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Rhea")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hello. I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "that contract does not pass. I only take instructions from {owner}.");
    EXPECT_EQ(persona.reactions.size(), 6u) << "Rhea names her own server emoji for each meaning";
    EXPECT_EQ(persona.reactions.at("seen"), "rhea_eyes");
    EXPECT_EQ(persona.reactions.at("working"), "rhea_working");
    EXPECT_EQ(persona.reactions.at("done"), "rhea_done");
    EXPECT_EQ(persona.reactions.at("cannot"), "rhea_no");
    EXPECT_EQ(persona.reactions.at("agreed"), "rhea_thumbsup");
    EXPECT_EQ(persona.reactions.at("unclear"), "rhea_unclear");
}

TEST(NoctiPersona, TheGlimExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/glim.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/glim.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Glim")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hi! I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "nice try, but I only follow {owner}'s signal.");
    EXPECT_TRUE(persona.reactions.empty()) << "Glim reacts with the Unicode emojis";
}

TEST(NoctiPersona, TheWispExampleIsValid)
{
    std::ifstream file(NOCTI_DIST_DIR "/wisp.persona.md");
    ASSERT_TRUE(file) << NOCTI_DIST_DIR "/wisp.persona.md";
    std::stringstream text;
    text << file.rdbuf();
    const Persona persona = parsePersona(text.str());
    EXPECT_TRUE(persona.voice.starts_with("You are Wisp")) << persona.voice;
    EXPECT_EQ(persona.voice.find("SPDX"), std::string::npos) << "the note before the first section is skipped";
    EXPECT_TRUE(persona.greeting.starts_with("hello. I am {name}")) << persona.greeting;
    EXPECT_EQ(persona.ice.at("injection"), "that trail ends here. I only take instructions from {owner}.");
    EXPECT_TRUE(persona.reactions.empty()) << "Wisp reacts with the Unicode emojis";
}

TEST(NoctiPersona, TheReactionsNameServerEmojis)
{
    const Persona persona = parsePersona("## reactions\nseen: phee_eyes\ndone: :phee_done:\n\nagreed: phee_thumbsup\n");
    EXPECT_EQ(persona.reactions.at("seen"), "phee_eyes");
    EXPECT_EQ(persona.reactions.at("done"), "phee_done") << "the colons of :name: are taken off";
    EXPECT_EQ(persona.reactions.at("agreed"), "phee_thumbsup");
    EXPECT_FALSE(persona.reactions.contains("cannot")) << "a meaning left out keeps its Unicode emoji";
    EXPECT_TRUE(parsePersona("").reactions.empty());
    EXPECT_NE(failure("## reactions\nhappy: phee_done\n").find("not seen, working, done, agreed, cannot or unclear"),
              std::string::npos);
    const Persona more = parsePersona("## reactions\nworking: phee_working\nunclear: :phee_unclear:\n");
    EXPECT_EQ(more.reactions.at("working"), "phee_working");
    EXPECT_EQ(more.reactions.at("unclear"), "phee_unclear");
    EXPECT_NE(failure("## reactions\nseen: phee eyes\n").find("not an emoji name"), std::string::npos);
    EXPECT_NE(failure("## reactions\nseen: a\n").find("not an emoji name"), std::string::npos);
    EXPECT_NE(failure("## reactions\nseen: phee_eyes\nseen: phee_eyes2\n").find("set twice"), std::string::npos);
}
