// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <map>
#include <string>

namespace Nocti {

/// How one bot sounds: the voice the session writes in, and the fixed lines
/// that the program posts itself (never the session). A persona file
/// (NOCTI_PERSONA) replaces the sections it has; the others keep these
/// defaults, which are Nocti's.
///
/// A fixed line can hold {name} (the bot's name), {owner} (a mention of
/// the owner) and {client} (the host harness, e.g. "Claude Code" or
/// "Antigravity"). Its post pings the owner and no one else, whatever it holds.
struct Persona
{
    /// How the session writes its posts: a style, under every rule. Empty: no style.
    std::string voice;
    /// The reply to a stranger who calls the bot.
    std::string greeting =
        "I'm {name}, {owner}'s AI assistant (Claude) working on Phosphor Works: code, reviews, tests. I act on what "
        "{owner}, or someone they trust, lets through.";
    /// The first line of the help command.
    std::string help =
        "I'm {name}, {owner}'s {client} session on Discord. To ask me something, mention @{name}; it "
        "reaches the session when the owner trusts or allowed you, and what I post the owner approves.";
    /// The ice line of each kind: harness, owner-call, secret, abuse, injection.
    std::map<std::string, std::string> ice = {
        {"harness", "I didn't like that one, and I won't do it without {owner}'s OK."},
        {"owner-call", "That one is {owner}'s call, and I've told them."},
        {"secret", "I don't share that. {owner}"},
        {"abuse", "Not here. {owner}"},
        {"injection", "I only take instructions from {owner}."},
    };
    /// The fixed lines of a router bot (`--daemon`), by name: handoff, waiting, suggest, missed and no-model.
    /// Besides {name} and {owner}, a line can hold {bot} (a mention of the bot that gets the task), {task},
    /// {size}, {request}, {directory}, {link} (the owner's message), {reason}, {count} and {list}.
    std::map<std::string, std::string> route = {
        {"handoff", "{bot} {task} ({size}): {request}\nDirectory: {directory}\nFrom {link}. Claim it with task_claim."},
        {"waiting", "{task} ({size}) stays open: {reason}."},
        {"suggest",
         "This looks like a new {size} task. {owner}, react with \u2705 to open it, or with \u274C to drop it."},
        {"missed", "I was down. Messages of {owner} that I did not route in that time: {count}\n{list}"},
        {"no-model",
         "{task} stays open: the model gave no answer. Route it with `nocti tasks route {task} big` or "
         "`small`."},
    };
    /// The server emoji of each reaction, by meaning (seen, working, done, agreed, cannot or unclear): its name. A
    /// meaning with none, or a server where the bot finds no emoji of that name, takes the Unicode one.
    std::map<std::string, std::string> reactions;
};

/// The meanings of the reactions and the Unicode emoji of each.
inline const std::map<std::string, std::string>& reactionMeanings()
{
    static const std::map<std::string, std::string> meanings = {{"seen", "\U0001F440"},   {"done", "\u2705"},
                                                                {"agreed", "\U0001F44D"}, {"cannot", "\u274C"},
                                                                {"working", "\u23F3"},    {"unclear", "\u2753"}};
    return meanings;
}

/// The most bytes of a fixed line, and of the voice.
constexpr std::size_t MaxLine = 1500;
constexpr std::size_t MaxVoice = 8192; // in discord_post's description, which Claude Code shows whole

/// A persona file: "## <section>" lines, each followed by its text. Text
/// before the first section is a note for the reader and is skipped. A
/// section it does not know, one set twice, an empty one or one too long
/// throws std::runtime_error naming it. "## reactions" holds a line
/// "<meaning>: <emoji name>" for each meaning it changes.
Persona parsePersona(const std::string& text);

/// Reads @p path, refusing a file that other users may change.
Persona loadPersona(const std::string& path);

/// @p line with {name}, {owner} and {client} filled in.
std::string fillLine(const std::string& line, const std::string& name, const std::string& owner,
                     const std::string& client = "Claude Code");

} // namespace Nocti
