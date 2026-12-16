// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AskRules.h"

#include <gtest/gtest.h>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

/// The reason of the default rule that makes @p command ask; empty when none does.
std::string asks(const std::string& command, const std::string& cwd = "/home/me/Projects/phosphor-works/workspace")
{
    const auto rule = askFor(command, cwd, defaultAskRules());
    return rule ? rule->reason : std::string();
}

/// The input of Claude Code's PreToolUse hook for a Bash call, with the keys that a session sends.
Json bash(const std::string& command)
{
    return {{"session_id", "0b6f1c1e-0000-4000-8000-000000000001"},
            {"transcript_path", "/home/me/.claude/projects/x/0b6f1c1e.jsonl"},
            {"cwd", "/home/me/Projects/phosphor-works/workspace"},
            {"permission_mode", "default"},
            {"hook_event_name", "PreToolUse"},
            {"tool_name", "Bash"},
            {"tool_input", {{"command", command}, {"description", "Runs a command"}}},
            {"tool_use_id", "toolu_000000000000000000000001"}};
}

} // namespace

TEST(AskRules, ATagAsks)
{
    EXPECT_NE(asks("git tag v1.2.3"), "");
    EXPECT_NE(asks("git tag -a v1.2.3 -m release"), "");
    EXPECT_NE(asks("git -C ../Afterglow tag -s v0.3.0"), "");
    EXPECT_NE(asks("git tag -d v1.2.3"), "");
    EXPECT_NE(asks("cd ../PlasmaZones && git tag v3.6.4 && git push origin v3.6.4"), "");
    EXPECT_NE(asks("git push origin v3.6.4"), "");
    EXPECT_NE(asks("git push --tags"), "");
    EXPECT_NE(asks("git push origin refs/tags/v1.0.0"), "");
    EXPECT_NE(asks("GIT_COMMITTER_DATE=now git tag v1.2.3"), "");
    EXPECT_NE(asks("GIT_COMMITTER_NAME=\"A B\" git tag v1.2.3"), "");
    EXPECT_NE(asks("git push --follow-tags"), "");
    EXPECT_NE(asks("git push --mirror"), "");
    EXPECT_NE(asks("git --no-pager tag v1.2.3"), "");
}

TEST(AskRules, ListingTagsDoesNotAsk)
{
    EXPECT_EQ(asks("git tag"), "");
    EXPECT_EQ(asks("git tag -l 'v3.*'"), "");
    EXPECT_EQ(asks("git tag --list"), "");
    EXPECT_EQ(asks("git tag --sort=-creatordate | head"), "");
    EXPECT_EQ(asks("git tag --contains abc123"), "");
    EXPECT_EQ(asks("git tag -n5"), "");
    EXPECT_EQ(asks("git tag -v v1.2.3"), "");
    EXPECT_EQ(asks("git tag 2>/dev/null"), "");
    EXPECT_EQ(asks("git tag > tags.txt"), "");
    EXPECT_EQ(asks("git --no-pager tag --list"), "");
    EXPECT_EQ(asks("git describe --tags"), "");
    EXPECT_EQ(asks("git fetch --tags"), "");
    EXPECT_EQ(asks("git commit -m 'docs: say when to git tag v1.2.3'"), "");
    EXPECT_EQ(asks("git push origin v3.6"), ""); // a release branch, which only a pull request changes
}

TEST(AskRules, AReleaseAsks)
{
    EXPECT_NE(asks("gh release create v1.2.3 --notes x"), "");
    EXPECT_NE(asks("gh release edit v1.2.3 --draft=false"), "");
    EXPECT_NE(asks("gh release upload v1.2.3 a.tar.gz"), "");
    EXPECT_NE(asks("gh release delete v1.2.3"), "");
    EXPECT_EQ(asks("gh release view v1.2.3"), "");
    EXPECT_EQ(asks("gh release list -R phosphorworks/PlasmaZones"), "");
}

TEST(AskRules, APackagingDispatchAsks)
{
    EXPECT_NE(asks("gh workflow run release.yml -R phosphorworks/packaging -f tag=v3.6.4"), "");
    EXPECT_NE(asks("gh workflow run build.yml", "/home/me/Projects/phosphor-works/packaging"), "");
    EXPECT_NE(asks("gh workflow run build.yml", "/home/me/Projects/phosphor-works/.worktrees/x/packaging/obs"), "");
    EXPECT_NE(asks("gh api -X POST repos/phosphorworks/packaging/dispatches -f event_type=release"), "");
    EXPECT_NE(asks("gh api repos/phosphorworks/packaging/actions/workflows/release.yml/dispatches -f ref=main"), "");
    // Another repository's workflow, and a read of packaging, do not ask.
    EXPECT_EQ(asks("gh workflow run superbuild.yml -R phosphorworks/workspace"), "");
    EXPECT_EQ(asks("gh run list -R phosphorworks/packaging"), "");
    EXPECT_EQ(asks("gh workflow view release.yml -R phosphorworks/packaging"), "");
}

TEST(AskRules, AForcedPushWithoutALeaseAsks)
{
    EXPECT_NE(asks("git push --force"), "");
    EXPECT_NE(asks("git push --force origin fix-x"), "");
    EXPECT_NE(asks("git push -f origin fix-x"), "");
    EXPECT_NE(asks("git push -uf origin fix-x"), "");
    EXPECT_NE(asks("git push origin +fix-x"), "");
    EXPECT_NE(asks("git -C ../Afterglow push origin fix-x --force"), "");
    EXPECT_NE(asks("git --git-dir=../x/.git push -f"), "");
    EXPECT_EQ(asks("git push --force-with-lease origin fix-x"), "");
    EXPECT_EQ(asks("git push --force-with-lease=fix-x:abc origin fix-x"), "");
    EXPECT_EQ(asks("git push --force-if-includes --force-with-lease origin fix-x"), "");
    EXPECT_EQ(asks("git push -u origin fix-x"), "");
    EXPECT_EQ(asks("git push origin fix-feature"), "");
}

TEST(AskRules, WordsBeforeACommandDoNotHideIt)
{
    // A loop over the repositories is an ordinary way to tag the suite.
    EXPECT_NE(asks("for r in A B; do git -C ../$r tag v1.0.0; done"), "");
    EXPECT_NE(asks("if true; then git push --force; fi"), "");
    EXPECT_NE(asks("{ git push -f; }"), "");
    EXPECT_NE(asks("! git push -f"), "");
    EXPECT_NE(asks("time git push -f origin x"), "");
    EXPECT_NE(asks("env X=1 gh release create v1.0.0"), "");
    EXPECT_NE(asks("command git tag v1.0.0"), "");
    EXPECT_NE(asks("while read r; do gh release create $r; done < list"), "");
    EXPECT_EQ(asks("for r in A B; do git -C ../$r status; done"), "");
}

TEST(AskRules, ALineBreakInACommandDoesNotHideIt)
{
    EXPECT_NE(asks("git push \\\n  --force origin fix-x"), "");
    EXPECT_NE(asks("gh workflow run release.yml \\\n  -R phosphorworks/packaging"), "");
    EXPECT_NE(asks("git push origin fix-x \"--force\""), "");
    EXPECT_NE(asks("gh workflow run x.yml -f note='two\nlines' -R phosphorworks/packaging"), "");
}

TEST(AskRules, AnAssignmentAloneTakesNoTimeAndHidesNothing)
{
    // An assignment that is a command of its own, with a long value and with a quote that does not end.
    const std::string longValue(4000, 'a');
    EXPECT_EQ(asks("BUILD=/tmp/build-foo-123; cmake -B $BUILD"), "");
    EXPECT_EQ(asks("PATH=/usr/local/bin:$PATH"), "");
    EXPECT_EQ(asks("X=" + longValue), "");
    EXPECT_NE(asks("X=" + longValue + "; git tag v1.0.0"), "");
    EXPECT_NE(asks("URL=https://example.org/a/long/path/to/a/file.tar.gz && git push --force"), "");
    EXPECT_EQ(asks("MSG=it\\'s_a_long_value_with_a_quote_in_it_and_more_text cmd"), "");
    EXPECT_NE(asks("MSG=it\\'s_a_long_value_with_a_quote_in_it_and_more_text git tag v1.0.0"), "");
    // Many words before a command take one pass over the line.
    std::string many;
    for (int i = 0; i < 100000; ++i)
        many += "! ";
    EXPECT_NE(asks(many + "git tag v1.0.0"), "");
    EXPECT_EQ(shellCommands("A=1"), (std::vector<std::string>{"A=1"}));
    EXPECT_EQ(shellCommands("A='x y' B=\"z w\" C=a\\ b git status"), (std::vector<std::string>{"git status"}));
    EXPECT_EQ(shellCommands("env"), (std::vector<std::string>{"env"}));
    EXPECT_EQ(shellCommands("sudo env X=1 time git tag v1"), (std::vector<std::string>{"git tag v1"}));
}

TEST(AskRules, ACommentDoesNotHideTheNextCommand)
{
    EXPECT_NE(asks("# don't forget the lease\ngit push --force"), "");
    EXPECT_NE(asks("ls # it's here\ngit tag v1.0.0"), "");
    EXPECT_EQ(asks("# git tag v1.0.0"), "");
    EXPECT_EQ(asks("echo a#b"), "");
    // An escaped space before # is part of a word, not the start of a comment.
    EXPECT_NE(asks("git commit -m fix\\ #12 ; git tag v1.0.0"), "");
}

TEST(AskRules, AMergeDoesNotAsk)
{
    EXPECT_EQ(asks("../workspace/tools/pr-wait --merge workspace#70"), "");
    EXPECT_EQ(asks("tools/pr-wait --merge --in-order phosphor-libs#80 PlasmaZones#1330"), "");
    EXPECT_EQ(asks("gh pr merge 70 --rebase"), "");
    EXPECT_EQ(asks("gh pr merge 70 -R phosphorworks/packaging --rebase --delete-branch"), "");
}

TEST(AskRules, TheHookAnswersAskWithTheReason)
{
    const auto answer = askHookAnswer(bash("git tag v1.2.3"), defaultAskRules());
    ASSERT_TRUE(answer);
    const Json& output = (*answer)["hookSpecificOutput"];
    EXPECT_EQ(output["hookEventName"], "PreToolUse");
    EXPECT_EQ(output["permissionDecision"], "ask");
    EXPECT_EQ(output["permissionDecisionReason"], "a tag: no tag without the owner's word");
}

TEST(AskRules, TheHookNeverAllows)
{
    // No match: no answer at all, so the client's own settings decide.
    EXPECT_FALSE(askHookAnswer(bash("ls"), defaultAskRules()));
    EXPECT_FALSE(askHookAnswer(bash("gh pr merge 70"), defaultAskRules()));
    // Not a Bash call, or not a hook input.
    EXPECT_FALSE(
        askHookAnswer({{"tool_name", "Write"}, {"tool_input", {{"command", "git tag v1"}}}}, defaultAskRules()));
    EXPECT_FALSE(askHookAnswer(Json::array(), defaultAskRules()));
    EXPECT_FALSE(askHookAnswer({{"tool_name", "Bash"}, {"tool_input", {{"command", 7}}}}, defaultAskRules()));
    EXPECT_FALSE(askHookAnswer({{"tool_name", 7}, {"tool_input", {{"command", "git tag v1"}}}}, defaultAskRules()));
    for (const auto& rule : defaultAskRules())
        EXPECT_EQ(rule.action, "ask");
}

TEST(AskRules, ARulesFileAddsAndPasses)
{
    auto rules = parseAskRules(Json::parse(R"([
        {"pattern": "^git tag test-", "action": "pass"},
        {"pattern": "^rm -rf", "reason": "a recursive delete"}
    ])"));
    rules.insert(rules.end(), defaultAskRules().begin(), defaultAskRules().end());
    EXPECT_FALSE(askFor("git tag test-1", "/", rules));
    EXPECT_TRUE(askFor("git tag v1.0.0", "/", rules));
    EXPECT_EQ(askFor("rm -rf build", "/", rules)->reason, "a recursive delete");
    // A pass rule ends the rules for its own command only.
    EXPECT_TRUE(askFor("git tag test-1 && git tag v1.0.0", "/", rules));
    EXPECT_THROW(parseAskRules(Json::object()), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"reason": "x"}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": "x", "action": "allow"}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": "x"}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": "(", "reason": "x"}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": "x", "reason": 7}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": "x", "reason": "y", "cwd": 5}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": "x", "action": null}])")), std::runtime_error);
    EXPECT_THROW(parseAskRules(Json::parse(R"([{"pattern": 5}])")), std::runtime_error);
}

TEST(AskRules, ShellCommandsSplitOutsideQuotes)
{
    EXPECT_EQ(shellCommands("cd a && git status; ls | wc -l"),
              (std::vector<std::string>{"cd a", "git status", "ls", "wc -l"}));
    EXPECT_EQ(shellCommands("git commit -m 'a; b && c'"), (std::vector<std::string>{"git commit -m a; b && c"}));
    EXPECT_EQ(shellCommands("A=1 B=2 git tag x"), (std::vector<std::string>{"git tag x"}));
    EXPECT_EQ(shellCommands("echo $(git tag v1)"), (std::vector<std::string>{"echo $", "git tag v1"}));
    EXPECT_EQ(shellCommands("A=\"x y\" B='z' env C=1 sudo git status"), (std::vector<std::string>{"git status"}));
    EXPECT_EQ(shellCommands("ls # a comment; git tag x\npwd"), (std::vector<std::string>{"ls", "pwd"}));
    EXPECT_EQ(shellCommands("git push \\\n -f"), (std::vector<std::string>{"git push   -f"}));
    EXPECT_TRUE(shellCommands("  ").empty());
}
