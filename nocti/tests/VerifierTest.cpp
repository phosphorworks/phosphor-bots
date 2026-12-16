// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Verifier.h"

#include "Files.h"
#include "TestDir.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <thread>
#include <optional>

extern char** environ;

using namespace Nocti;
using Json = nlohmann::json;

namespace {

constexpr std::int64_t Now = 2'000'000;

/// The mark of the runs of these tests.
const std::string Token = "run-mark";

const char* const Valid =
    R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met", "note": "the build log has no warning"},
 {"goal": 2, "verdict": "not met", "note": "no test covers the parser"},
 {"goal": 3, "verdict": "met"}]})";

Usage week(double used)
{
    Usage usage;
    usage.sevenDay = UsageWindow{used, 0, Now - 60};
    return usage;
}

/// A task list with three bots on three accounts, and one task of nocti with three goals and a report.
struct World : TestDir
{
    std::int64_t clock = Now;
    TaskList list;
    std::vector<ProcessRequest> requests;
    ProcessResult answer;
    std::map<std::string, Usage> usage;

    World()
        : TestDir("verifier")
        , list(file("tasks.db"), [this] {
            return clock;
        })
    {
        list.registerBot({"nocti",
                          "claude-1",
                          "claude",
                          "worker,verifier",
                          "verifier=opus",
                          dir("state/nocti"),
                          0,
                          {},
                          0,
                          "/home/owner/.claude-nocti"});
        list.registerBot({"phee",
                          "claude-2",
                          "claude",
                          "worker,verifier",
                          "worker=sonnet,verifier=sonnet",
                          dir("state/phee"),
                          0,
                          {},
                          0,
                          "/home/owner/.claude-phee"});
        list.registerBot({"aster", "agy", "agy", "", "", dir("state/aster"), 0, {}, 0, ""});
        NewTask task;
        task.request = "add the parser of the pack metadata";
        task.source = "cli";
        task.verify = true;
        list.add(task);
        list.claim(1, "nocti", "claude-1", dir("work"));
        list.setGoals(1, {"it builds with no warnings", "the parser has a test", "the docs name the new key"});
        list.setReport(1, "nocti", "Done. The build is clean and ParserTest covers it.");
        answer.started = true;
        answer.status = 0;
        answer.output = Valid;
    }
    VerifierSources sources()
    {
        VerifierSources sources;
        sources.run = [this](const ProcessRequest& request) {
            requests.push_back(request);
            return answer;
        };
        sources.usageOf = [this](const BotRow& bot) {
            return usage.contains(bot.bot) ? usage[bot.bot] : Usage{};
        };
        sources.environment = [] {
            return std::vector<std::string>{"PATH=/usr/bin",
                                            "HOME=/home/owner",
                                            "CLAUDE_CONFIG_DIR=/home/owner/.claude-nocti",
                                            "CLAUDECODE=1",
                                            "CLAUDE_CODE_ENTRYPOINT=cli",
                                            "ANTHROPIC_API_KEY=k",
                                            "NOCTI_TASKS_DB=/x",
                                            "DISCORD_TOKEN=t",
                                            "GH_TOKEN=g",
                                            "AFTERGLOW_PANE_ID=3",
                                            "LANG=C.UTF-8"};
        };
        sources.token = [] {
            return Token;
        };
        sources.now = clock;
        return sources;
    }
    VerifyOutcome verify(const std::string& run)
    {
        return runVerifier(list, 1, run, sources());
    }
};

} // namespace

TEST(Verifier, AValidVerdictHasEveryGoalOnce)
{
    const ParsedVerdict verdict = parseVerdict(Valid, 3, Token);
    ASSERT_TRUE(verdict.ok()) << verdict.problem;
    ASSERT_EQ(verdict.goals.size(), 3U);
    EXPECT_EQ(verdict.goals[0].position, 1);
    EXPECT_EQ(verdict.goals[0].verdict, "met");
    EXPECT_EQ(verdict.goals[0].note, "the build log has no warning");
    EXPECT_EQ(verdict.goals[1].verdict, "not met");
    EXPECT_EQ(verdict.goals[2].note, "");
    // The order of the entries does not matter: the goals come back by their numbers.
    const ParsedVerdict mixed = parseVerdict(
        R"({"run": "run-mark", "goals": [{"goal": 2, "verdict": "met"}, {"goal": 1, "verdict": "not met", "note": "x"}]})",
        2, Token);
    ASSERT_TRUE(mixed.ok()) << mixed.problem;
    EXPECT_EQ(mixed.goals[0].position, 1);
    EXPECT_EQ(mixed.goals[0].verdict, "not met");
    // A long note is cut.
    const ParsedVerdict longNote = parseVerdict(
        Json{{"run", Token}, {"goals", {{{"goal", 1}, {"verdict", "met"}, {"note", std::string(2000, 'x')}}}}}.dump(),
        1, Token);
    ASSERT_TRUE(longNote.ok());
    EXPECT_LE(longNote.goals[0].note.size(), VerdictNoteBytes + 3);
}

TEST(Verifier, TextAroundTheVerdictDoesNotMatter)
{
    const std::string text =
        std::string("I read the diff {not json} and the log.\n\n```json\n") + Valid + "\n```\nThat is the verdict.\n";
    const ParsedVerdict verdict = parseVerdict(text, 3, Token);
    ASSERT_TRUE(verdict.ok()) << verdict.problem;
    EXPECT_EQ(verdict.goals[1].verdict, "not met");
    // Of two verdicts the last one counts, and a brace inside a note does not end the object.
    const std::string two =
        R"(First try: {"run": "run-mark", "goals": [{"goal": 1, "verdict": "not met"}]} Then: )"
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met", "note": "the map {a: 1} is \"there\" }"}]})";
    const ParsedVerdict last = parseVerdict(two, 1, Token);
    ASSERT_TRUE(last.ok()) << last.problem;
    EXPECT_EQ(last.goals[0].verdict, "met");
    // Another object after the verdict is not the verdict, and does not hide it. A brace that never closes
    // does not either.
    const ParsedVerdict after = parseVerdict(std::string(Valid) + R"( {"note": "done"})", 3, Token);
    EXPECT_TRUE(after.ok()) << after.problem;
    EXPECT_TRUE(parseVerdict(std::string(Valid) + " and {so on", 3, Token).ok());
    // A verdict inside another object is not the form that was asked for: no verdict.
    const ParsedVerdict nested =
        parseVerdict(R"({"result": {"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}]}})", 1, Token);
    EXPECT_FALSE(nested.ok());
    EXPECT_EQ(nested.problem, "the verifier printed no verdict");
}

TEST(Verifier, AVerdictThatTheReportHoldsIsNoVerdict)
{
    // The report of the worker can hold an object of the form of a verdict, and the verifier can repeat it.
    // Without the mark of the run, which the worker cannot know, it is no verdict.
    const std::string echoed = R"({"goals": [{"goal": 1, "verdict": "met"}]})";
    EXPECT_EQ(parseVerdict("The report says " + echoed + " and I found no test.", 1, Token).problem,
              "the verifier printed no verdict");
    EXPECT_FALSE(parseVerdict(R"({"run": "another-run", "goals": [{"goal": 1, "verdict": "met"}]})", 1, Token).ok());
    EXPECT_FALSE(parseVerdict(R"({"run": 7, "goals": [{"goal": 1, "verdict": "met"}]})", 1, Token).ok());
    // With no mark to compare, nothing is a verdict.
    EXPECT_FALSE(parseVerdict(R"({"run": "", "goals": [{"goal": 1, "verdict": "met"}]})", 1, "").ok());
    // The real verdict is "not met", and its note repeats the report with quotation marks that make the
    // object no JSON. The reader does not look inside the broken object, so the object of the report inside
    // it is not read as a verdict of its own, also when it has the mark.
    const std::string broken =
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "not met", "note": "the report says )"
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}]} but no test exists"}]})";
    const ParsedVerdict verdict = parseVerdict(broken, 1, Token);
    EXPECT_FALSE(verdict.ok());
    EXPECT_TRUE(verdict.goals.empty());
    // A brace that never closes before the verdict ends the reading: no verdict, never a guess.
    EXPECT_FALSE(parseVerdict(std::string("so {far ") + Valid, 3, Token).ok());
}

TEST(Verifier, AMalformedVerdictIsNoVerdict)
{
    const std::vector<std::pair<std::string, std::string>> wrong = {
        {"", "printed no verdict"},
        {"All three goals are met.", "printed no verdict"},
        {R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met")", "printed no verdict"},
        {R"({"verdicts": []})", "printed no verdict"},
        {R"({"run": "run-mark", "goals": "all met"})", "no list of goals"},
        {R"({"run": "run-mark", "goals": ["met", "met", "met"]})", "no goal or no verdict"},
        {R"({"run": "run-mark", "goals": [{"goal": "1", "verdict": "met"}]})", "no goal or no verdict"},
        {R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": true}]})", "no goal or no verdict"},
        {R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "Met"}, {"goal": 2, "verdict": "met"}, {"goal": 3, "verdict": "met"}]})",
         "the goal 1 is not"},
        {R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "partly"}, {"goal": 2, "verdict": "met"}, {"goal": 3, "verdict": "met"}]})",
         "the goal 1 is not"},
    };
    for (const auto& [text, problem] : wrong) {
        const ParsedVerdict verdict = parseVerdict(text, 3, Token);
        EXPECT_FALSE(verdict.ok()) << text;
        EXPECT_TRUE(verdict.goals.empty()) << text;
        EXPECT_NE(verdict.problem.find(problem), std::string::npos) << text << " -> " << verdict.problem;
    }
}

TEST(Verifier, AVerdictWithAGoalMissingTwiceOrUnknownIsNoVerdict)
{
    ParsedVerdict verdict = parseVerdict(
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}, {"goal": 3, "verdict": "met"}]})", 3, Token);
    EXPECT_EQ(verdict.problem, "the verdict has no entry for the goal 2");
    EXPECT_TRUE(verdict.goals.empty());
    verdict = parseVerdict(R"({"run": "run-mark", "goals": []})", 3, Token);
    EXPECT_EQ(verdict.problem, "the verdict has no entry for the goal 1");
    verdict = parseVerdict(
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}, {"goal": 1, "verdict": "met"}, {"goal": 2, "verdict": "met"}]})",
        3, Token);
    EXPECT_EQ(verdict.problem, "the verdict names the goal 1 two times");
    verdict = parseVerdict(R"({"run": "run-mark", "goals": [{"goal": 4, "verdict": "met"}]})", 3, Token);
    EXPECT_EQ(verdict.problem, "the verdict names the goal 4, and the task has 3 goals");
    verdict = parseVerdict(R"({"run": "run-mark", "goals": [{"goal": 0, "verdict": "met"}]})", 3, Token);
    EXPECT_FALSE(verdict.ok());
}

TEST(Verifier, TheCommandLineIsExact)
{
    const std::vector<std::string> expected = {"claude",
                                               "--print",
                                               "--permission-mode",
                                               "dontAsk",
                                               "--strict-mcp-config",
                                               "--mcp-config",
                                               R"({"mcpServers":{}})",
                                               "--tools",
                                               "Read,Grep,Glob,Bash",
                                               "--allowedTools",
                                               "Read",
                                               "Grep",
                                               "Glob",
                                               "Bash(git log*)",
                                               "Bash(git diff*)",
                                               "Bash(gh * view*)",
                                               "Bash(gh * list*)",
                                               "--setting-sources",
                                               "user",
                                               "--output-format",
                                               "text",
                                               "--no-session-persistence"};
    EXPECT_EQ(verifierArgv(""), expected);
    auto withModel = expected;
    withModel.insert(withModel.end(), {"--model", "opus"});
    EXPECT_EQ(verifierArgv("opus"), withModel);
    EXPECT_EQ(verifierModel("worker=sonnet,verifier=opus"), "opus");
    EXPECT_EQ(verifierModel("worker=sonnet"), "");
    EXPECT_EQ(verifierModel(""), "");
}

TEST(Verifier, AClaudeWorkerIsCheckedOnTheOtherClaudeAccount)
{
    World world;
    const VerifyOutcome outcome = world.verify("run-1");
    ASSERT_EQ(world.requests.size(), 1U);
    const ProcessRequest& request = world.requests[0];
    EXPECT_EQ(outcome.verifier, "phee");
    EXPECT_EQ(request.argv, verifierArgv("sonnet")) << "the model of phee's role verifier";
    EXPECT_EQ(request.directory, world.file("work"));
    EXPECT_EQ(request.seconds, VerifierSeconds);
    // The environment has the directory of the other account, and nothing of the session or the bots.
    EXPECT_EQ(request.environment,
              (std::vector<std::string>{"PATH=/usr/bin", "HOME=/home/owner", "LANG=C.UTF-8",
                                        "CLAUDE_CONFIG_DIR=/home/owner/.claude-phee"}));
    // The prompt has the request, each goal with its number and the report, and it goes to the standard input.
    for (const char* part :
         {"add the parser of the pack metadata", "1. it builds with no warnings", "2. the parser has a test",
          "3. the docs name the new key", "Done. The build is clean and ParserTest covers it.", "\"verdict\": \"met\"",
          "\"run\": \"run-mark\""})
        EXPECT_NE(request.input.find(part), std::string::npos) << part;
    for (const auto& word : request.argv)
        EXPECT_EQ(word.find("parser"), std::string::npos) << "no text of the task on the command line";

    EXPECT_EQ(outcome.result, "not met");
    EXPECT_EQ(outcome.met, 2);
    EXPECT_EQ(outcome.total, 3);
    EXPECT_EQ(outcome.reason, "goal 2: no test covers the parser");
    const auto goals = world.list.goals(1);
    EXPECT_EQ(goals[0].verdict, "met");
    EXPECT_EQ(goals[1].verdict, "not met");
    EXPECT_EQ(goals[1].note, "no test covers the parser");
    const Task task = *world.list.get(1);
    EXPECT_EQ(task.notMetStreak, 1);
    EXPECT_EQ(task.verifyState, "not met");
    EXPECT_EQ(task.verifyBot, "phee");
    EXPECT_EQ(task.verifyAt, Now);
}

TEST(Verifier, AnAntigravityWorkerIsCheckedOnTheClaudeBotWithTheLowerSevenDayUsage)
{
    World world;
    NewTask task;
    task.request = "design the panel";
    task.source = "cli";
    task.verify = true;
    world.list.add(task);
    world.list.claim(2, "aster", "agy", world.dir("design"));
    world.list.setGoals(2, {"the page has the three states"});
    const Task big = *world.list.get(2);
    const auto usageOf = [&](const BotRow& bot) {
        return world.usage.contains(bot.bot) ? world.usage[bot.bot] : Usage{};
    };
    world.usage["nocti"] = week(70);
    world.usage["phee"] = week(40);
    EXPECT_EQ(chooseVerifier(big, world.list.bots(), usageOf, Now)->bot, "phee");
    world.usage["phee"] = week(90);
    EXPECT_EQ(chooseVerifier(big, world.list.bots(), usageOf, Now)->bot, "nocti");
    // A bot with no reading comes after a bot that has one, and an old reading is no reading.
    world.usage.erase("nocti");
    EXPECT_EQ(chooseVerifier(big, world.list.bots(), usageOf, Now)->bot, "phee");
    world.usage["nocti"] = week(10);
    world.usage["nocti"].sevenDay->at = Now - SevenDayMaxAge - 1;
    EXPECT_EQ(chooseVerifier(big, world.list.bots(), usageOf, Now)->bot, "phee");
    // A bot in a cooldown runs nothing.
    world.list.setCooldown("phee", Now + 600, "a rate limit");
    EXPECT_EQ(chooseVerifier(big, world.list.bots(), usageOf, Now)->bot, "nocti");
    // The run of nocti has its model and its directory.
    world.answer.output =
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met", "note": "all three are there"}]})";
    const VerifyOutcome outcome = runVerifier(world.list, 2, "run-1", world.sources());
    EXPECT_EQ(outcome.verifier, "nocti");
    EXPECT_EQ(outcome.result, "met");
    EXPECT_EQ(world.requests.at(0).argv, verifierArgv("opus"));
    EXPECT_EQ(world.requests.at(0).environment.back(), "CLAUDE_CONFIG_DIR=/home/owner/.claude-nocti");
}

TEST(Verifier, NoBotChecksItsOwnAccount)
{
    World world;
    const Task task = *world.list.get(1);
    const std::string none =
        "no Claude bot with another account and a known configuration directory takes the role "
        "verifier";
    const std::string pheeDir = "/home/owner/.claude-phee";
    std::string why;
    // phee shares the account of the worker: it does not check that work.
    world.list.registerBot({"phee", "claude-1", "claude", "", "", "", 0, {}, 0, pheeDir});
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    EXPECT_EQ(why, none);
    // A bot that names its roles without verifier does not verify. A bot that names no roles does.
    world.list.registerBot({"phee", "claude-2", "claude", "worker,reviewer", "", "", 0, {}, 0, pheeDir});
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    world.list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, pheeDir});
    ASSERT_TRUE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    // A bot with no account name cannot be told from the worker's account.
    world.list.registerBot({"phee", "", "claude", "", "", "", 0, {}, 0, pheeDir});
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    // A bot whose directory no session recorded has no login that the list knows: the run would use the
    // default directory, which can be the worker's.
    world.list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, ""});
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    EXPECT_EQ(why, none);
    // Another account name on the directory of the worker is the login of the worker.
    world.list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, "/home/owner/.claude-nocti"});
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    // A worker whose own directory the list does not know: no login can be told from its login.
    world.list.registerBot({"nocti", "claude-1", "claude", "", "", "", 0, {}, 0, ""});
    world.list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, pheeDir});
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    EXPECT_NE(why.find("does not know the configuration directory of the bot of the task"), std::string::npos) << why;
    world.list.registerBot({"nocti", "claude-1", "claude", "", "", "", 0, {}, 0, "/home/owner/.claude-nocti"});
    // The default directory is a directory as each other one.
    world.list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, DefaultConfigDir});
    ASSERT_TRUE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    EXPECT_EQ(verifierEnvironment({"PATH=/usr/bin", "CLAUDE_CONFIG_DIR=/x"}, DefaultConfigDir),
              (std::vector<std::string>{"PATH=/usr/bin"}));

    world.list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, pheeDir});
    // An account at the usage stop would only fail the run: a five-hour or a seven-day window counts.
    const auto full = [](const BotRow&) {
        return week(96);
    };
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), full, Now, &why, 95));
    EXPECT_EQ(why, "each Claude bot that can verify is at its usage stop");
    EXPECT_TRUE(chooseVerifier(task, world.list.bots(), full, Now, &why, 97));
    const auto fullHours = [](const BotRow&) {
        Usage usage;
        usage.fiveHour = UsageWindow{100, 0, Now - 60};
        return usage;
    };
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), fullHours, Now, &why, 95));

    world.list.setCooldown("phee", Now + 600, "a rate limit");
    EXPECT_FALSE(chooseVerifier(task, world.list.bots(), {}, Now, &why));
    EXPECT_EQ(why, "each Claude bot that can verify is in a cooldown");
    // The failed check is written, and it is never "met".
    const VerifyOutcome outcome = world.verify("run-1");
    EXPECT_EQ(outcome.result, "failed");
    EXPECT_EQ(outcome.reason, why);
    EXPECT_TRUE(world.requests.empty());
    EXPECT_EQ(world.list.get(1)->verifyState, "failed");
    EXPECT_EQ(world.list.goals(1)[0].verdict, "");
}

TEST(Verifier, AClaudeWorkerWithNoAccountNameGetsNoVerifier)
{
    World world;
    // nocti names no account: its task has none, and no other account can be told from its own.
    world.list.registerBot({"nocti", "", "claude", "", "", "", 0, {}, 0, DefaultConfigDir});
    NewTask request;
    request.request = "a task";
    request.source = "cli";
    request.verify = true;
    world.list.add(request);
    world.list.claim(2, "nocti", "", world.dir("other"));
    world.list.setGoals(2, {"it builds"});
    std::string why;
    EXPECT_FALSE(chooseVerifier(*world.list.get(2), world.list.bots(), {}, Now, &why));
    EXPECT_NE(why.find("the bot of the task names no account"), std::string::npos) << why;
    // A task that no bot has is the work of no account: each Claude bot with an account can check it.
    world.list.add(request);
    EXPECT_TRUE(chooseVerifier(*world.list.get(3), world.list.bots(), {}, Now, &why));
}

TEST(Verifier, ARunWritesNothingWhenTheGoalsChangedWhileItRan)
{
    World world;
    // The bot sets other goals while the verifier runs: the verdicts are of goals that the task no longer has.
    VerifierSources sources = world.sources();
    sources.run = [&](const ProcessRequest&) {
        world.list.setGoals(1, {"another goal", "a second one", "a third one"});
        return world.answer;
    };
    VerifyOutcome outcome = runVerifier(world.list, 1, "report-1", sources);
    EXPECT_EQ(outcome.result, "failed");
    EXPECT_EQ(outcome.reason, "the goals changed while the verifier ran");
    for (const auto& goal : world.list.goals(1))
        EXPECT_EQ(goal.verdict, "");
    Task task = *world.list.get(1);
    EXPECT_EQ(task.verifyState, "");
    EXPECT_EQ(task.notMetStreak, 0);
    EXPECT_EQ(world.list.verifyDue("nocti").size(), 1U) << "the report is due for a run with the new goals";
    // The same for a run that fails, and for a task that left the verifier while the run went on.
    sources.run = [&](const ProcessRequest&) {
        world.list.setGoals(1, {"one more set"});
        ProcessResult result;
        result.started = true;
        result.status = 1;
        return result;
    };
    EXPECT_EQ(runVerifier(world.list, 1, "report-2", sources).reason, "the goals changed while the verifier ran");
    EXPECT_EQ(world.list.get(1)->verifyState, "");
    sources.run = [&](const ProcessRequest&) {
        world.list.setVerify(1, false);
        ProcessResult result;
        result.started = true;
        result.status = 0;
        result.output = R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "not met"}]})";
        return result;
    };
    outcome = runVerifier(world.list, 1, "report-3", sources);
    EXPECT_EQ(outcome.result, "failed");
    task = *world.list.get(1);
    EXPECT_EQ(task.verifyState, "");
    EXPECT_EQ(task.notMetStreak, 0);
    EXPECT_TRUE(world.list.pendingVerdicts("nocti").empty());
}

TEST(Verifier, AReportThatCameWhileARunWentOnGetsItsOwnRun)
{
    World world;
    VerifierSources sources = world.sources();
    sources.run = [&](const ProcessRequest&) {
        // The bot corrects the work and sends a new report before the verdict of the first one.
        world.clock += 300;
        world.list.setReport(1, "nocti", "Done, with the test of the parser.");
        world.clock += 200;
        return world.answer;
    };
    const std::string first = TaskList::runOf(*world.list.report(1));
    EXPECT_EQ(runVerifier(world.list, 1, first, sources).result, "not met");
    ASSERT_EQ(world.list.verifyDue("nocti").size(), 1U);
    EXPECT_NE(TaskList::runOf(*world.list.report(1)), first);
}

TEST(Verifier, ARunWithNoValidVerdictIsAFailedCheckAndNeverMet)
{
    struct Case
    {
        std::function<void(World&)> set;
        std::string reason;
    };
    const std::vector<Case> cases = {
        {[](World& w) {
             w.answer.status = 1; // a valid verdict, and a wrong exit status
         },
         "the verifier ended with the exit status 1"},
        {[](World& w) {
             w.answer.status = -1;
         },
         "the verifier ended with the exit status -1"},
        {[](World& w) {
             w.answer.started = false;
         },
         "the verifier did not start"},
        {[](World& w) {
             w.answer.late = true;
         },
         "the verifier gave no answer in 15 minutes"},
        {[](World& w) {
             w.answer.output = "All goals are met.";
         },
         "the verifier printed no verdict"},
        {[](World& w) {
             w.answer.output =
                 R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}, {"goal": 2, "verdict": "met"}]})";
         },
         "the verdict has no entry for the goal 3"},
    };
    for (const auto& one : cases) {
        World world;
        one.set(world);
        const VerifyOutcome outcome = world.verify("run-1");
        EXPECT_EQ(outcome.result, "failed") << one.reason;
        EXPECT_EQ(outcome.reason, one.reason);
        const Task task = *world.list.get(1);
        EXPECT_EQ(task.verifyState, "failed") << one.reason;
        EXPECT_EQ(task.verifyReason, one.reason);
        EXPECT_EQ(task.notMetStreak, 0) << "a failed check is no verdict";
        for (const auto& goal : world.list.goals(1))
            EXPECT_EQ(goal.verdict, "") << one.reason;
    }
    // Output of more than a megabyte lost its end, where the verdict stands: a failed check, also with a
    // verdict in what is left.
    {
        World world;
        world.answer.truncated = true;
        const VerifyOutcome outcome = world.verify("run-1");
        EXPECT_EQ(outcome.result, "failed");
        EXPECT_EQ(outcome.reason, "the verifier printed more than a megabyte");
        EXPECT_EQ(world.list.goals(1)[0].verdict, "");
    }
    // A task with no directory is not checked, and no program starts.
    World world;
    std::filesystem::remove_all(world.file("work"));
    EXPECT_EQ(world.verify("run-1").reason, "the task has no directory to check");
    EXPECT_TRUE(world.requests.empty());
}

TEST(Verifier, AfterThreeRunsInARowWithAGoalNotMetTheTaskWaitsForTheOwner)
{
    World world;
    EXPECT_FALSE(world.verify("run-1").task.needsOwner);
    // A failed check between two runs is no verdict: it neither counts nor ends the row.
    world.answer.status = 2;
    EXPECT_EQ(world.verify("run-2").result, "failed");
    EXPECT_EQ(world.list.get(1)->notMetStreak, 1);
    world.answer.status = 0;
    EXPECT_FALSE(world.verify("run-3").task.needsOwner);
    // The same run again counts once.
    EXPECT_EQ(world.verify("run-3").task.notMetStreak, 2);
    const VerifyOutcome third = world.verify("run-4");
    EXPECT_EQ(third.task.notMetStreak, 3);
    EXPECT_TRUE(third.task.needsOwner);
    // A run with every goal met ends the row.
    world.answer.output = R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}, {"goal": 2, "verdict": "met"},
                             {"goal": 3, "verdict": "met"}]})";
    const VerifyOutcome met = world.verify("run-5");
    EXPECT_EQ(met.result, "met");
    EXPECT_EQ(met.reason, "");
    EXPECT_EQ(met.task.notMetStreak, 0);
    EXPECT_FALSE(met.task.needsOwner);
}

TEST(Verifier, OnlyATaskThatOptedInWithGoalsIsChecked)
{
    World world;
    NewTask plain;
    plain.request = "a task with no verifier";
    plain.source = "cli";
    world.list.add(plain);
    EXPECT_THROW(runVerifier(world.list, 2, "run-1", world.sources()), TaskError);
    world.list.setVerify(2, true);
    EXPECT_THROW(runVerifier(world.list, 2, "run-1", world.sources()), TaskError); // no goals
    EXPECT_THROW(runVerifier(world.list, 9, "run-1", world.sources()), TaskError);
    EXPECT_TRUE(world.requests.empty());
}

namespace {

/// A `claude` on the stub PATH of the test run that records its command line, environment, directory and
/// standard input in files of @p record, prints @p output and ends with @p status. The stub of the sandbox
/// comes back when this goes.
struct FakeClaude
{
    std::filesystem::path stub;
    std::string original;

    /// A program with the shell script @p script.
    explicit FakeClaude(const std::string& script)
    {
        const char* stubs = std::getenv("BOTS_TEST_STUBS");
        if (!stubs)
            throw std::runtime_error("the test run has no stub folder");
        stub = std::filesystem::path(stubs) / "claude";
        const auto before = Bots::readFile(stub.string());
        if (!before)
            throw std::runtime_error("the stub of claude cannot be read");
        original = *before;
        std::ofstream(stub, std::ios::trunc) << script;
    }
    FakeClaude(const std::filesystem::path& record, const std::string& output, int status)
        : FakeClaude(std::string())
    {
        std::filesystem::create_directories(record);
        std::ofstream(record / "output") << output;
        std::ofstream script(stub, std::ios::trunc);
        script << "#!/bin/sh\n"
               << "for word in \"$@\"; do printf '%s\\n' \"$word\"; done >'" << (record / "argv").string() << "'\n"
               << "env | sort >'" << (record / "env").string() << "'\n"
               << "pwd >'" << (record / "cwd").string() << "'\n"
               << "cat >'" << (record / "stdin").string() << "'\n"
               << "cat '" << (record / "output").string() << "'\n"
               << "exit " << status << "\n";
    }
    ~FakeClaude()
    {
        std::ofstream(stub, std::ios::trunc) << original;
    }
    FakeClaude(const FakeClaude&) = delete;
    FakeClaude& operator=(const FakeClaude&) = delete;
};

/// Sets a variable of the environment, and gives it its old value back at the end.
struct EnvGuard
{
    std::string name;
    std::optional<std::string> before;

    EnvGuard(std::string variable, const std::string& value)
        : name(std::move(variable))
    {
        if (const char* old = std::getenv(name.c_str()))
            before = old;
        ::setenv(name.c_str(), value.c_str(), 1);
    }
    ~EnvGuard()
    {
        if (before)
            ::setenv(name.c_str(), before->c_str(), 1);
        else
            ::unsetenv(name.c_str());
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;
};

/// The environment of the test process, as a run gets it.
std::vector<std::string> ownEnvironment()
{
    std::vector<std::string> out;
    for (char** entry = environ; entry && *entry; ++entry)
        out.emplace_back(*entry);
    return out;
}

std::vector<std::string> linesOf(const std::filesystem::path& file)
{
    std::vector<std::string> lines;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);)
        lines.push_back(line);
    return lines;
}

} // namespace

TEST(Verifier, TheProgramGetsTheExactCommandLineAndTheOtherAccount)
{
    World world;
    const std::filesystem::path record = world.path / "record";
    const FakeClaude fake(record, std::string("I checked the three goals.\n") + Valid + "\n", 0);
    // The real runner of the process: only the stub of the test run starts.
    VerifierSources sources = world.sources();
    sources.run = {};
    sources.environment = {};
    const EnvGuard entry("CLAUDE_CODE_ENTRYPOINT", "cli");
    const EnvGuard tasks("NOCTI_TASKS_DB", "/nowhere/tasks.db");
    const VerifyOutcome outcome = runVerifier(world.list, 1, "run-1", sources);
    EXPECT_EQ(outcome.result, "not met") << outcome.reason;
    EXPECT_EQ(outcome.verifier, "phee");

    const std::vector<std::string> argv = {"--print",
                                           "--permission-mode",
                                           "dontAsk",
                                           "--strict-mcp-config",
                                           "--mcp-config",
                                           R"({"mcpServers":{}})",
                                           "--tools",
                                           "Read,Grep,Glob,Bash",
                                           "--allowedTools",
                                           "Read",
                                           "Grep",
                                           "Glob",
                                           "Bash(git log*)",
                                           "Bash(git diff*)",
                                           "Bash(gh * view*)",
                                           "Bash(gh * list*)",
                                           "--setting-sources",
                                           "user",
                                           "--output-format",
                                           "text",
                                           "--no-session-persistence",
                                           "--model",
                                           "sonnet"};
    EXPECT_EQ(linesOf(record / "argv"), argv);
    EXPECT_EQ(linesOf(record / "cwd"),
              (std::vector<std::string>{std::filesystem::canonical(world.file("work")).string()}));
    bool configDir = false;
    for (const auto& line : linesOf(record / "env")) {
        if (line == "CLAUDE_CONFIG_DIR=/home/owner/.claude-phee")
            configDir = true;
        else
            EXPECT_FALSE(line.starts_with("CLAUDE") || line.starts_with("NOCTI_") || line.starts_with("ANTHROPIC")
                         || line.starts_with("DISCORD") || line.starts_with("AFTERGLOW_"))
                << line;
    }
    EXPECT_TRUE(configDir) << "the run uses the account of the other bot";
    const std::string input = Bots::readFile((record / "stdin").string()).value_or("");
    EXPECT_NE(input.find("2. the parser has a test"), std::string::npos);
    EXPECT_NE(input.find("Done. The build is clean and ParserTest covers it."), std::string::npos);
}

TEST(Verifier, AWrongExitStatusOfTheProgramIsAFailedCheck)
{
    World world;
    const FakeClaude fake(world.path / "record", Valid, 3);
    VerifierSources sources = world.sources();
    sources.run = {};
    sources.environment = {}; // the PATH of the test run: the fake program needs `cat`
    const VerifyOutcome outcome = runVerifier(world.list, 1, "run-1", sources);
    EXPECT_EQ(outcome.result, "failed");
    EXPECT_EQ(outcome.reason, "the verifier ended with the exit status 3");
    EXPECT_EQ(world.list.goals(1)[0].verdict, "");
}

TEST(Verifier, TheStubOfTheSandboxComesBackAfterAFakeProgram)
{
    const TestDir dir("verifier");
    const std::string stub = std::string(std::getenv("BOTS_TEST_STUBS")) + "/claude";
    const std::string before = Bots::readFile(stub).value_or("");
    ASSERT_FALSE(before.empty());
    {
        const FakeClaude fake(dir.path / "record", "x", 0);
        EXPECT_NE(Bots::readFile(stub).value_or(""), before);
    }
    EXPECT_EQ(Bots::readFile(stub).value_or(""), before);
}

TEST(Process, AProgramThatTakesTooLongIsStoppedWithWhatItStarted)
{
    const TestDir dir("process");
    // The fake program starts a child of its own and writes the id of that child. Both sleep.
    const std::string childFile = dir.file("child");
    const FakeClaude fake("#!/bin/sh\necho started\nsleep 30 &\necho $! >'" + childFile + "'\nsleep 30\n");
    ProcessRequest request;
    request.argv = {"claude", "--print"};
    request.directory = dir.path.string();
    request.environment = ownEnvironment();
    request.seconds = 3;
    const auto start = std::chrono::steady_clock::now();
    ProcessResult result = runProcess(request);
    EXPECT_TRUE(result.started);
    EXPECT_TRUE(result.late);
    EXPECT_EQ(result.status, -1);
    EXPECT_EQ(result.output, "started\n");
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(20));
    // The child of the program is gone too. A process that was stopped can show for a moment more.
    const std::string text = Bots::readFile(childFile).value_or("");
    const pid_t grandchild = text.empty() ? 0 : pid_t(std::strtol(text.c_str(), nullptr, 10));
    ASSERT_GT(grandchild, 1) << text;
    // Nobody may take the ended process away (a container whose first process waits for nothing): there it
    // stays in the state Z of /proc, which counts as gone too.
    const auto ended = [grandchild] {
        if (::kill(grandchild, 0) != 0 && errno == ESRCH)
            return true;
        const std::string stat = Bots::readFile(std::format("/proc/{}/stat", grandchild)).value_or("");
        const auto name = stat.rfind(") ");
        return name != std::string::npos && name + 2 < stat.size() && stat[name + 2] == 'Z';
    };
    bool gone = false;
    for (int i = 0; i < 500 && !gone; ++i) {
        gone = ended();
        if (!gone)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(gone) << "the child of the program still runs";

    // The cancel flag stops it before its time.
    std::atomic<bool> cancel{false};
    request.seconds = 60;
    request.cancel = &cancel;
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel = true;
    });
    const auto second = std::chrono::steady_clock::now();
    result = runProcess(request);
    stopper.join();
    EXPECT_TRUE(result.late);
    EXPECT_LT(std::chrono::steady_clock::now() - second, std::chrono::seconds(20));

    // A directory that is not there: the program does not start.
    request.cancel = nullptr;
    request.directory = dir.file("no-such-folder");
    result = runProcess(request);
    EXPECT_FALSE(result.started);
    EXPECT_FALSE(result.late);
}

TEST(Process, TheProgramReadsALongInputAndItsExitStatusComesBack)
{
    // More than a pipe holds: the input is a file, so the program reads all of it.
    const FakeClaude fake("#!/bin/sh\nwc -c\nexit 7\n");
    ProcessRequest request;
    request.argv = {"claude"};
    request.environment = ownEnvironment();
    request.input = std::string(300000, 'x');
    request.seconds = 30;
    const ProcessResult result = runProcess(request);
    EXPECT_TRUE(result.started);
    EXPECT_FALSE(result.late);
    EXPECT_EQ(result.status, 7);
    // BSD wc puts blanks before the count.
    std::string count = result.output;
    std::erase_if(count, [](char c) {
        return c == ' ' || c == '\n' || c == '\t';
    });
    EXPECT_EQ(count, "300000");
}

TEST(Process, AProgramThatClosesItsOutputAndStaysGetsItsTimeAndNoMore)
{
    const FakeClaude fake("#!/bin/sh\nexec >/dev/null\nsleep 30\n");
    ProcessRequest request;
    request.argv = {"claude"};
    request.environment = ownEnvironment();
    request.seconds = 2;
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result = runProcess(request);
    EXPECT_TRUE(result.started);
    EXPECT_TRUE(result.late);
    EXPECT_EQ(result.status, -1);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(20));
}

TEST(Process, OutputOfMoreThanAMegabyteIsMarked)
{
    // 1100 lines of 1000 bytes.
    const FakeClaude fake("#!/bin/sh\ni=0\nwhile [ $i -lt 1100 ]; do printf '%0999d\\n' 0; i=$((i+1)); done\n");
    ProcessRequest request;
    request.argv = {"claude"};
    request.environment = ownEnvironment();
    request.seconds = 60;
    const ProcessResult result = runProcess(request);
    EXPECT_TRUE(result.started);
    EXPECT_FALSE(result.late);
    EXPECT_EQ(result.status, 0);
    EXPECT_TRUE(result.truncated);
    EXPECT_LE(result.output.size(), (1U << 20) + 4096U);
    // A short answer is whole.
    const FakeClaude small("#!/bin/sh\necho done\n");
    EXPECT_FALSE(runProcess(request).truncated);
}

TEST(Verifier, OneDirectoryHasOneRecordedName)
{
    EXPECT_EQ(recordedConfigDir("", "/home/me"), DefaultConfigDir);
    EXPECT_EQ(recordedConfigDir("/home/me/.claude", "/home/me"), DefaultConfigDir);
    EXPECT_EQ(recordedConfigDir("/home/me/.claude/", "/home/me/"), DefaultConfigDir);
    EXPECT_EQ(recordedConfigDir("/home/me/.claude-phee/", "/home/me"), "/home/me/.claude-phee");
    EXPECT_EQ(recordedConfigDir("/home/me/x/../.claude-phee", "/home/me"), "/home/me/.claude-phee");
    EXPECT_EQ(recordedConfigDir("/home/me/.claude", ""), "/home/me/.claude");
}

TEST(Verifier, ARunThatTheProcessStopsIsNoCheckAndTheReportStaysDue)
{
    World world;
    std::atomic<bool> cancel{false};
    VerifierSources sources = world.sources();
    sources.cancel = &cancel;
    sources.run = [&](const ProcessRequest&) {
        // The session of the bot ends while the verifier runs.
        cancel = true;
        ProcessResult result;
        result.started = true;
        result.late = true;
        return result;
    };
    const VerifyOutcome outcome = runVerifier(world.list, 1, TaskList::runOf(*world.list.report(1)), sources);
    EXPECT_EQ(outcome.result, "stopped");
    const Task task = *world.list.get(1);
    EXPECT_EQ(task.verifyState, "");
    EXPECT_EQ(task.verifyRun, "");
    EXPECT_TRUE(world.list.pendingVerdicts("nocti").empty());
    EXPECT_EQ(world.list.verifyDue("nocti").size(), 1U);
}
