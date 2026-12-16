// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AskRules.h"

#include "Settings.h"

#include <cctype>
#include <format>
#include <regex>
#include <set>
#include <string_view>
#include <stdexcept>

namespace Nocti {

using Json = nlohmann::json;

const std::vector<AskRule>& defaultAskRules()
{
    // Each pattern starts at the first word of one command (shellCommands). `git` can take options before its
    // subcommand, such as `-C DIR`, `-c NAME=VALUE` or `--no-pager`.
    static const std::string git = R"(^git(\s+(-[cC]\s+\S+|--\S+))*\s+)";
    static const std::vector<AskRule> rules = {
        // `git tag` with nothing (or only a redirect) after it, or with an option that only lists or
        // verifies, makes no tag.
        {git + R"(tag(?!\s*($|\d*[<>]))(?!\s+(-l|--list|-n\d*|-v|--verify|--contains|--no-contains|--points-at|--merged|--no-merged|--sort\S*|--format\S*|--column\S*)(\s|$)))",
         "a tag: no tag without the owner's word", "ask", ""},
        {git + R"(push\b.*(\s--tags\b|\s--follow-tags\b|\s--mirror\b|\srefs/tags/|\s\+?v\d+\.\d+\.\d+))",
         "a push of a tag: no release without the owner's word", "ask", ""},
        {R"(^gh\s+release\s+(create|edit|delete|upload)\b)", "a release: no release without the owner's word", "ask",
         ""},
        {R"(^gh\s+workflow\s+run\b.*packaging)", "a packaging dispatch: no dispatch without the owner's word", "ask",
         ""},
        {R"(^gh\s+workflow\s+run\b)", "a packaging dispatch: no dispatch without the owner's word", "ask",
         R"((^|/)packaging(/|$))"},
        {R"(^gh\s+api\b.*packaging\S*/dispatches\b)", "a packaging dispatch: no dispatch without the owner's word",
         "ask", ""},
        // A lease is the safe form. `--force`, `-f` and a `+` before a branch are not.
        {git + R"(push\b.*(\s--force(\s|$)|\s-[a-zA-Z]*f[a-zA-Z]*(\s|$)|\s\+[^\s+]))",
         "a forced push without a lease: use --force-with-lease", "ask", ""},
    };
    return rules;
}

std::vector<AskRule> parseAskRules(const Json& rows)
{
    if (!rows.is_array())
        throw std::runtime_error("the rules are not a JSON list");
    std::vector<AskRule> rules;
    int number = 0;
    for (const auto& row : rows) {
        ++number;
        if (!row.is_object() || !row.contains("pattern") || !row["pattern"].is_string())
            throw std::runtime_error(std::format("rule {}: it needs a \"pattern\"", number));
        AskRule rule;
        rule.pattern = row["pattern"].get<std::string>();
        rule.action = "ask";
        for (const auto& [key, into] :
             {std::pair{"reason", &rule.reason}, {"action", &rule.action}, {"cwd", &rule.cwd}}) {
            const auto it = row.find(key);
            if (it == row.end())
                continue;
            if (!it->is_string())
                throw std::runtime_error(std::format("rule {}: \"{}\" is not a text", number, key));
            *into = it->get<std::string>();
        }
        if (rule.action != "ask" && rule.action != "pass")
            throw std::runtime_error(std::format("rule {}: the action \"{}\" is not ask or pass", number, rule.action));
        if (rule.action == "ask" && rule.reason.empty())
            throw std::runtime_error(std::format("rule {}: an ask rule needs a \"reason\"", number));
        try {
            const std::regex pattern(rule.pattern);
            const std::regex cwd(rule.cwd);
        } catch (const std::regex_error&) {
            throw std::runtime_error(std::format("rule {}: its pattern is no regular expression", number));
        }
        rules.push_back(std::move(rule));
    }
    return rules;
}

namespace {

/// One command as the shell would see its words: without the quotes, and with a new line inside quotes as a
/// space, so that a pattern with `.*` reads over it.
std::string unquoted(const std::string& raw)
{
    std::string out;
    char quote = 0;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (quote) {
            if (c == '\\' && quote == '"' && i + 1 < raw.size())
                c = raw[++i];
            else if (c == quote) {
                quote = 0;
                continue;
            }
            out += c == '\n' ? ' ' : c;
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '\\' && i + 1 < raw.size()) {
            out += raw[++i];
        } else {
            out += c;
        }
    }
    return out;
}

/// The length of a NAME=VALUE word at the start of @p text with the white space after it, or 0 when the text
/// does not start with one or has nothing after it. The value can have quoted parts. One pass over the text.
std::size_t assignmentLength(std::string_view text)
{
    std::size_t at = 0;
    if (text.empty() || !(std::isalpha(static_cast<unsigned char>(text[0])) || text[0] == '_'))
        return 0;
    while (at < text.size() && (std::isalnum(static_cast<unsigned char>(text[at])) || text[at] == '_'))
        ++at;
    if (at >= text.size() || text[at] != '=')
        return 0;
    ++at;
    char quote = 0;
    for (; at < text.size(); ++at) {
        const char c = text[at];
        if (quote) {
            if (c == '\\' && quote == '"' && at + 1 < text.size())
                ++at;
            else if (c == quote)
                quote = 0;
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '\\' && at + 1 < text.size()) {
            ++at;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            break;
        }
    }
    const std::size_t value = at;
    while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
        ++at;
    return at > value && at < text.size() ? at : 0;
}

/// @p command without what can stand before a command and is not the command: a keyword of the shell, a
/// wrapper that runs its arguments, and NAME=VALUE words (its environment).
std::string withoutLead(const std::string& command)
{
    static const std::set<std::string_view> lead = {"do",    "then", "else",    "elif",    "if",   "while",
                                                    "until", "time", "command", "builtin", "exec", "env",
                                                    "nohup", "sudo", "!",       "{"};
    // The view moves over the text, so that many words before a command take one pass.
    std::string_view text = command;
    for (;;) {
        std::size_t cut = assignmentLength(text);
        if (!cut) {
            std::size_t word = 0;
            while (word < text.size() && !std::isspace(static_cast<unsigned char>(text[word])))
                ++word;
            std::size_t next = word;
            while (next < text.size() && std::isspace(static_cast<unsigned char>(text[next])))
                ++next;
            if (next > word && next < text.size() && lead.contains(text.substr(0, word)))
                cut = next;
        }
        if (!cut)
            return std::string(text);
        text.remove_prefix(cut);
    }
}

} // namespace

std::vector<std::string> shellCommands(const std::string& line)
{
    std::vector<std::string> commands;
    std::string current; // with its quotes, until the words before the command are gone
    char quote = 0;
    bool escaped = false; // the last character of current came after a backslash
    const auto end = [&] {
        std::string command = withoutLead(Bots::trim(current));
        current.clear();
        command = Bots::trim(unquoted(command));
        if (!command.empty())
            commands.push_back(std::move(command));
    };
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quote) {
            current += c;
            if (c == '\\' && quote == '"' && i + 1 < line.size())
                current += line[++i];
            else if (c == quote)
                quote = 0;
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
            current += c;
        } else if (c == '\\' && i + 1 < line.size()) {
            // A backslash before a new line joins two lines: the shell drops both.
            if (line[i + 1] == '\n') {
                ++i;
                current += ' ';
            } else {
                current += c;
                current += line[++i];
                escaped = true;
                continue;
            }
        } else if (c == '#' && !escaped && (current.empty() || current.back() == ' ' || current.back() == '\t')) {
            // A comment runs to the end of its line.
            while (i + 1 < line.size() && line[i + 1] != '\n')
                ++i;
        } else if (c == ';' || c == '\n' || c == '|' || c == '&' || c == '(' || c == ')') {
            end();
        } else {
            current += c;
        }
        escaped = false;
    }
    end();
    return commands;
}

std::optional<AskRule> askFor(const std::string& commandLine, const std::string& cwd, const std::vector<AskRule>& rules)
{
    for (const auto& command : shellCommands(commandLine)) {
        for (const auto& rule : rules) {
            try {
                if (!rule.cwd.empty() && !std::regex_search(cwd, std::regex(rule.cwd)))
                    continue;
                if (!std::regex_search(command, std::regex(rule.pattern)))
                    continue;
            } catch (const std::regex_error&) {
                continue;
            }
            if (rule.action == "ask")
                return rule;
            break; // pass: the next command
        }
    }
    return std::nullopt;
}

std::optional<Json> askHookAnswer(const Json& hook, const std::vector<AskRule>& rules)
{
    if (!hook.is_object() || !hook.contains("tool_name") || !hook["tool_name"].is_string()
        || hook["tool_name"].get<std::string>() != "Bash")
        return std::nullopt;
    const auto input = hook.find("tool_input");
    if (input == hook.end() || !input->is_object() || !input->contains("command") || !(*input)["command"].is_string())
        return std::nullopt;
    const std::string cwd = hook.contains("cwd") && hook["cwd"].is_string() ? hook["cwd"].get<std::string>() : "";
    const auto rule = askFor((*input)["command"].get<std::string>(), cwd, rules);
    if (!rule)
        return std::nullopt;
    Json answer = {
        {"hookSpecificOutput",
         {{"hookEventName", "PreToolUse"}, {"permissionDecision", "ask"}, {"permissionDecisionReason", rule->reason}}}};
    // In place: a JSON value converts to an optional in two ways, and GCC warns of the choice (-Wconversion).
    return std::optional<Json>(std::in_place, std::move(answer));
}

} // namespace Nocti
