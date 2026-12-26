// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

/// The rules a message passes before it reaches the session. Hidden letters
/// (zero-width, bidi overrides, Unicode tags; the joiners inside an emoji
/// pass) reject someone else's message: the session never gets its text.
/// Rules with action "reject" reject a non-owner message and caution the owner.
/// Rules with action "caution" add a caution the session sees beside the text.
namespace Nocti::Preharness {

struct CompiledRule
{
    std::string name;
    std::string action; ///< "caution" or "reject"
    std::string why;
    std::string patternText;
    std::regex pattern;
};

struct RuleSet
{
    int version = 1;
    std::vector<CompiledRule> rules;
};

struct SelfTestResult
{
    bool ok = false;
    int rulesChecked = 0;
    int casesChecked = 0;
    std::vector<std::string> errors;
};

struct Verdict
{
    std::string reject; ///< the rule that rejects it; empty: it may pass
    std::vector<std::string> cautions; ///< each rule it hit, with why
    bool hiddenLetter = false; ///< true only when the built-in hidden-letter check rejected the message
};

/// Parses, validates, compiles, and self-tests a JSON rule set.
/// Fails closed: returns std::nullopt and sets report.ok to false on any error.
std::optional<RuleSet> loadRuleSet(const nlohmann::json& doc, SelfTestResult& report);

/// Reads a JSON rule file at @p path and runs loadRuleSet().
std::optional<RuleSet> loadRuleSetFile(const std::string& path, SelfTestResult& report);

/// Returns the compiled built-in rule set.
const RuleSet& builtInRuleSet();

/// Runs the self-tests for all built-in rules.
SelfTestResult selfTestBuiltIns();

/// @p fromOwner: the owner's message is never rejected; what would reject
/// another's only adds a caution. When @p rules is null, uses builtInRuleSet().
Verdict inbound(std::string_view text, bool fromOwner, const RuleSet* rules = nullptr);

/// The code point of a hidden letter in @p text, or 0.
char32_t hiddenLetter(std::string_view text);

} // namespace Nocti::Preharness
