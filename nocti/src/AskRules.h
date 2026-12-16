// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Nocti {

/// One row of the rule table. A rule can make a bot ask the owner. It never allows a call: with no rule, or
/// with a `pass` rule, the client's own settings decide.
struct AskRule
{
    std::string pattern; ///< an ECMAScript regular expression, searched in one command of the call
    std::string reason; ///< what the prompt says ("a tag: only on the owner's word")
    std::string action = "ask"; ///< ask, or pass: the rules after it do not see the command
    std::string cwd; ///< when it is not empty: a regular expression that the directory of the call must match
};

/// The defaults: a tag, a release, a packaging dispatch and `git push --force` without a lease ask. A merge
/// does not ask.
const std::vector<AskRule>& defaultAskRules();

/// The rules of a JSON file: a list of {"pattern", "reason", "action", "cwd"}. They come before the defaults,
/// so a `pass` rule takes a default away. Throws std::runtime_error naming the row that is wrong.
std::vector<AskRule> parseAskRules(const nlohmann::json& rows);

/// The commands of a shell line: split at `;`, `&`, `|`, parentheses and a new line outside quotes. Each is
/// without its quotes, without a comment, and without what stands before its first word: a keyword of the shell
/// (`do`, `then`), a wrapper (`env`, `time`, `sudo`) and variable assignments. A here-document is not read as
/// one: each of its lines counts as a command.
std::vector<std::string> shellCommands(const std::string& line);

/// The first rule that matches a command of @p commandLine, run in @p cwd, when its action is ask.
std::optional<AskRule> askFor(const std::string& commandLine, const std::string& cwd,
                              const std::vector<AskRule>& rules);

/// The answer of the PreToolUse hook to its input @p hook (`tool_name`, `tool_input.command`, `cwd`): a
/// `permissionDecision` of `ask` with the rule's reason for a Bash call that a rule matches, else nothing.
std::optional<nlohmann::json> askHookAnswer(const nlohmann::json& hook, const std::vector<AskRule>& rules);

} // namespace Nocti
