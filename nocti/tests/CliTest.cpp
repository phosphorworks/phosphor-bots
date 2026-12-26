// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Cli.h"

#include "Rows.h"
#include "Session.h"
#include "Tasks.h"
#include "TestDir.h"
#include "TestSandbox.h"
#include "Usage.h"
#include "Version.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <tuple>

using namespace Nocti;

namespace {

constexpr std::int64_t Now = 1'797'400'000;

/// One run of a command mode: its exit status and what it printed.
struct Outcome
{
    int status = -1;
    std::string out;
    std::string err;
};

/// Runs the command modes against a temporary task list and state folder. No process starts: the runner
/// keeps the command lines.
struct Shell : TestDir
{
    std::vector<std::vector<std::string>> started;
    /// What a tool prints, by the last part of its path (run-slot, pr-wait, afterglow). Another one fails.
    std::map<std::string, std::string> answers;
    std::int64_t clock = Now;
    bool refresh = true; ///< given to the mode, so that the environment of the test run decides nothing
    std::vector<ProcessRequest> verifierRuns; ///< what `tasks verify` started: no real program starts
    ProcessResult verifierAnswer;
    std::map<std::string, std::string> variables; ///< the process variables that `check --bot` reads
    std::function<bool(const std::string&)> locked; ///< injected bot lock check
    CommandRunner customRun; ///< overrides answers map when set

    Shell()
        : TestDir("cli")
    {
    }
    Outcome run(std::vector<std::string> args, const std::string& input = {})
    {
        // The options stand before the words, as the text of `add` and `answer` takes all after its start.
        if (args[0] == "tasks" || args[0] == "status" || args[0] == "usage" || args[0] == "cooldown"
            || args[0] == "fleet" || args[0] == "config" || args[0] == "systems"
            || (args[0] == "check" && std::find(args.begin(), args.end(), "--bot") != args.end()))
            args.insert(args.begin() + 1, {"--db", file("tasks.db")});
        if (args[0] == "usage" || args[0] == "cooldown")
            args.insert(args.begin() + 1, {"--state", file("state")});
        CliEnv env;
        env.run = [this](const std::vector<std::string>& argv) -> std::optional<std::string> {
            started.push_back(argv);
            if (customRun)
                return customRun(argv);
            const auto answer = answers.find(std::filesystem::path(argv[0]).filename().string());
            return answer == answers.end() ? std::nullopt : std::optional<std::string>(answer->second);
        };
        env.locked = locked;
        env.now = [this] {
            return clock;
        };
        env.cwd = path.string();
        env.fleetRefresh = refresh;
        env.variable = [this](const std::string& name) -> std::optional<std::string> {
            const auto found = variables.find(name);
            return found == variables.end() ? std::nullopt : std::optional<std::string>(found->second);
        };
        env.verifier.run = [this](const ProcessRequest& request) {
            // The commands of the evidence (git, gh) print nothing here.
            if (request.argv.at(0) != "claude") {
                ProcessResult nothing;
                nothing.started = true;
                nothing.status = 0;
                return nothing;
            }
            verifierRuns.push_back(request);
            return verifierAnswer;
        };
        env.verifier.usageOf = [](const BotRow&) {
            return Usage{};
        };
        env.verifier.environment = [] {
            return std::vector<std::string>{"PATH=/usr/bin"};
        };
        env.verifier.token = [] {
            return std::string("run-mark");
        };
        std::istringstream in(input);
        std::ostringstream out;
        std::ostringstream err;
        const auto status = runCli(args, in, out, err, env);
        return {status.value_or(-1), out.str(), err.str()};
    }
};

} // namespace

TEST(Cli, OtherArgumentsAreTheBots)
{
    std::istringstream in;
    std::ostringstream out;
    EXPECT_FALSE(runCli({}, in, out, out));
    EXPECT_FALSE(runCli({"--bot", "phee"}, in, out, out));
    EXPECT_FALSE(runCli({"--version"}, in, out, out));
}

TEST(Cli, TheTasksModeRunsWithNoEnvFile)
{
    // No env file, no bot and no HOME: the mode needs only the file of the list.
    struct NoHome
    {
        std::string kept = std::getenv("HOME") ? std::getenv("HOME") : "";
        NoHome()
        {
            ::unsetenv("HOME");
        }
        ~NoHome()
        {
            if (!kept.empty())
                ::setenv("HOME", kept.c_str(), 1);
        }
    };
    Shell shell;
    Outcome added;
    {
        const NoHome noHome;
        added = shell.run({"tasks", "add", "--small", "check", "the", "OBS", "rebuild"});
    }
    EXPECT_EQ(added.status, 0) << added.err;
    EXPECT_EQ(added.out, "T-1 open · no bot · check the OBS rebuild\n");
    // A write tells Agent Fleet to read the list again.
    ASSERT_EQ(shell.started.size(), 1U);
    EXPECT_EQ(shell.started[0], (std::vector<std::string>{"aglow", "run", "agent-fleet", "refresh"}));
}

TEST(Cli, AddListShowRouteGiveCancel)
{
    Shell shell;
    shell.dir("work");
    EXPECT_EQ(shell.run({"tasks"}).out, "no tasks\n");
    EXPECT_EQ(
        shell.run({"tasks", "add", "--dir", "work", "--bot", "aster", "--big", "--verify", "design the panel"}).status,
        0);
    shell.run({"tasks", "add", "a second task"});
    const Outcome list = shell.run({"tasks", "list"});
    EXPECT_EQ(list.out, "T-1 open · aster · design the panel\nT-2 open · no bot · a second task\n");
    const Json json = Json::parse(shell.run({"tasks", "list", "--json"}).out);
    ASSERT_EQ(json.size(), 2U);
    EXPECT_EQ(json[0]["id"], "T-1");
    EXPECT_EQ(json[0]["directory"], (std::filesystem::canonical(shell.path) / "work").string());
    EXPECT_EQ(json[0]["size"], "big");
    EXPECT_EQ(json[0]["route_step"], "owner");
    EXPECT_TRUE(json[0]["verify"]);
    EXPECT_EQ(json[1]["route_step"], "");

    // After the first word of a request, all is the request: an option there is text.
    EXPECT_EQ(shell.run({"tasks", "add", "fix", "the", "--json", "output", "--bot", "x"}).out,
              "T-3 open · no bot · fix the --json output --bot x\n");
    shell.run({"tasks", "cancel", "T-3"});
    shell.clock += 1;
    EXPECT_EQ(shell.run({"tasks", "route", "T-1", "small"}).out, "T-1 open · no bot · design the panel\n");
    EXPECT_EQ(shell.run({"tasks", "give", "T-1", "phee"}).out, "T-1 open · phee · design the panel\n");
    EXPECT_EQ(shell.run({"tasks", "cancel", "1"}).out, "T-1 failed · phee · design the panel [canceled]\n");
    EXPECT_EQ(shell.run({"tasks", "list"}).out, "T-2 open · no bot · a second task\n");
    EXPECT_EQ(Json::parse(shell.run({"tasks", "list", "--all", "--json"}).out).size(), 3U);
    EXPECT_EQ(shell.run({"tasks", "list", "--today"}).out,
              "T-1 failed · phee · design the panel [canceled]\n"
              "T-3 failed · no bot · fix the --json output --bot x [canceled]\n");
    // Tomorrow, nothing ended today.
    shell.clock += 86400;
    EXPECT_EQ(shell.run({"tasks", "list", "--today"}).out, "no tasks\n");

    const Outcome shown = shell.run({"tasks", "show", "T-1"});
    EXPECT_NE(shown.out.find("request    design the panel"), std::string::npos);
    EXPECT_NE(shown.out.find("route      small · the owner"), std::string::npos);
    EXPECT_NE(shown.out.find("canceled"), std::string::npos);
    EXPECT_EQ(Json::parse(shell.run({"tasks", "show", "T-1", "--json"}).out)["events"].size(), 4U);
}

TEST(Cli, AnswerAndSet)
{
    Shell shell;
    shell.run({"tasks", "add", "a task"});
    {
        TaskList list(shell.file("tasks.db"));
        list.claim(1, "aster", "agy");
        list.ask(1, "aster", "Which base?", {"main", "v3.6"});
    }
    EXPECT_EQ(shell.run({"tasks", "answer", "T-1", "the", "v3.6", "branch"}).out, "T-1: answered\n");
    EXPECT_NE(shell.run({"tasks", "show", "T-1"}).out.find("answer: the v3.6 branch"), std::string::npos);
    // A repeat of the answer, and an answer for a question that is gone, change nothing, say so and are no
    // error: two windows can both answer.
    Outcome again = shell.run({"tasks", "answer", "T-1", "the", "v3.6", "branch"});
    EXPECT_EQ(again.status, 0);
    EXPECT_EQ(again.out, "T-1 has this answer already: nothing changed\n");
    again = shell.run({"tasks", "answer", "T-1", "x"});
    EXPECT_EQ(again.status, 0);
    EXPECT_EQ(again.out, "T-1 has no open question: nothing changed\n");
    EXPECT_EQ(again.err, "");
    EXPECT_NE(shell.run({"tasks", "show", "T-1"}).out.find("answer: the v3.6 branch"), std::string::npos);
    const std::size_t refreshes = shell.started.size();
    const Json gone = Json::parse(shell.run({"tasks", "answer", "T-1", "--json", "x"}).out);
    EXPECT_EQ(gone["result"], "gone");
    EXPECT_EQ(gone["task"], "T-1");
    EXPECT_TRUE(gone["question"].is_null());
    EXPECT_EQ(shell.started.size(), refreshes) << "an answer that changed nothing tells Agent Fleet nothing";
    EXPECT_EQ(shell.run({"tasks", "answer", "T-9", "x"}).status, 1);

    // The view names the question that it showed, and gives the text after "--".
    {
        TaskList list(shell.file("tasks.db"));
        list.ask(1, "aster", "Which name?", {"--panel", "bar"});
    }
    Json needs = Json::parse(shell.run({"tasks", "needs", "--json"}).out);
    ASSERT_EQ(needs.size(), 1U);
    EXPECT_EQ(needs[0]["kind"], "question");
    EXPECT_NE(shell.run({"tasks", "needs"}).out.find("question aster T-1: Which name? [--panel | bar]"),
              std::string::npos);
    std::vector<std::string> argv = needs[0]["actions"][0]["argv"].get<std::vector<std::string>>();
    ASSERT_EQ(argv.at(0), "nocti");
    argv.erase(argv.begin());
    const Outcome picked = shell.run(argv);
    EXPECT_EQ(picked.status, 0) << picked.err;
    EXPECT_EQ(picked.out, "T-1: answered\n");
    EXPECT_NE(shell.run({"tasks", "show", "T-1"}).out.find("answer: --panel"), std::string::npos);
    EXPECT_EQ(shell.run(argv).out, "T-1 has this answer already: nothing changed\n");
    const Json answered =
        Json::parse(shell.run({"tasks", "answer", "T-1", "--question", "2", "--json", "--", "--panel"}).out);
    EXPECT_EQ(answered["result"], "repeat");
    EXPECT_EQ(answered["question"]["answer"], "--panel");
    EXPECT_EQ(shell.run({"tasks", "needs"}).out, "nothing waits for the owner\n");
    // Two open questions: an answer with no number changes nothing, and its exit status is 1.
    {
        TaskList list(shell.file("tasks.db"));
        list.ask(1, "aster", "Which color?", {});
        list.ask(1, "aster", "Which size?", {});
    }
    const Outcome unclear = shell.run({"tasks", "answer", "T-1", "blue"});
    EXPECT_EQ(unclear.status, 1);
    EXPECT_NE(unclear.err.find("T-1 has 2 open questions (3, 4): name one with --question N"), std::string::npos)
        << unclear.err;
    EXPECT_EQ(Json::parse(shell.run({"tasks", "needs", "--json"}).out).size(), 2U);
    EXPECT_EQ(shell.run({"tasks", "answer", "T-1", "--question", "two", "x"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "answer", "T-1", "--question", "9", "x"}).status, 1);
    EXPECT_EQ(shell.run({"tasks", "list", "--question", "1"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "needs", "now"}).status, 2);

    EXPECT_NE(shell.run({"tasks", "set"}).out.find("usage-stop = 95"), std::string::npos);
    EXPECT_NE(shell.run({"tasks", "set", "usage-stop", "90"}).out.find("usage-stop = 90"), std::string::npos);
    EXPECT_EQ(Json::parse(shell.run({"tasks", "set", "slot-ask", "--json"}).out), (Json{{"slot-ask", "on"}}));
    EXPECT_EQ(shell.run({"tasks", "set", "usage-stop", "200"}).status, 1);
    EXPECT_EQ(shell.run({"tasks", "set", "color", "red"}).status, 1);
}

TEST(Cli, GoalsReportAndVerdictsOfATask)
{
    Shell shell;
    const std::string work = shell.dir("work");
    shell.run({"tasks", "add", "--verify", "--dir", work, "add", "the", "parser"});
    EXPECT_EQ(shell.run({"tasks", "goal", "T-1", "it", "builds", "--with", "no", "warnings"}).out, "T-1: 1 goal\n");
    EXPECT_EQ(shell.run({"tasks", "goal", "T-1", "the parser has a test"}).out, "T-1: 2 goals\n");
    EXPECT_EQ(shell.run({"tasks", "goal", "T-1", "the parser has a test"}).out, "T-1: 2 goals\n"); // a repeat
    EXPECT_EQ(Json::parse(shell.run({"tasks", "goal", "T-1", "--json", "the docs name the key"}).out)["goals"].size(),
              3U);
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.registerBot({"nocti", "claude-1", "claude", "", "", "", 0, {}, 0, "/home/owner/.claude-nocti"});
        list.registerBot(
            {"phee", "claude-2", "claude", "", "verifier=sonnet", "", 0, {}, 0, "/home/owner/.claude-phee"});
        list.claim(1, "nocti", "claude-1");
        list.setReport(1, "nocti", "Done. The build is clean.");
    }
    // The card of a list says that the report is there.
    Json listed = Json::parse(shell.run({"tasks", "list", "--json"}).out);
    EXPECT_EQ(listed[0]["report_sent"], true);
    EXPECT_EQ(listed[0]["goals_total"], 3);
    EXPECT_EQ(Json::parse(shell.run({"status", "--json"}).out)["tasks"][0]["report_sent"], true);

    // One run now: two of three goals are met, and the exit status says that not all are.
    shell.verifierAnswer.started = true;
    shell.verifierAnswer.status = 0;
    shell.verifierAnswer.output =
        R"(Checked. {"run": "run-mark", "goals": [{"goal": 1, "verdict": "met", "note": "clean"},
        {"goal": 2, "verdict": "not met", "note": "no test covers it"}, {"goal": 3, "verdict": "met"}]})";
    Outcome run = shell.run({"tasks", "verify", "T-1"});
    EXPECT_EQ(run.status, 1);
    EXPECT_EQ(run.out, "T-1: 2 of 3 goals met, checked on the account of phee\nNot met: goal 2: no test covers it\n");
    ASSERT_EQ(shell.verifierRuns.size(), 1U);
    EXPECT_EQ(shell.verifierRuns[0].argv, verifierArgv("sonnet"));
    EXPECT_EQ(shell.verifierRuns[0].directory, work);
    EXPECT_EQ(shell.verifierRuns[0].environment.back(), "CLAUDE_CONFIG_DIR=/home/owner/.claude-phee");
    EXPECT_EQ(shell.started.back(), (std::vector<std::string>{"aglow", "run", "agent-fleet", "refresh"}));

    // show prints the request, the goals with their verdicts, the report and the verdict line.
    const std::string shown = shell.run({"tasks", "show", "T-1"}).out;
    for (const char* line : {"request    add the parser", "  met      it builds --with no warnings: clean",
                             "  not met  the parser has a test: no test covers it", "  met      the docs name the key",
                             "goals      verifier: on for this task\n",
                             "           2/3 goals met · nocti did the work, checked on the account of phee at ",
                             "1 run in a row with a goal not met.", "report     Done. The build is clean.",
                             "progress   2/3\n", "question   none\n", "Three \"not met\" in a row go to Needs you.",
                             "\n           Claude in print mode on claude-2 (phee)\n"})
        EXPECT_NE(shown.find(line), std::string::npos) << line << "\n" << shown;
    const Json full = Json::parse(shell.run({"tasks", "show", "T-1", "--json"}).out);
    EXPECT_EQ(full["goals"][1]["verdict"], "not met");
    EXPECT_EQ(full["report"], "Done. The build is clean.");
    EXPECT_EQ(full["report_sent"], true);
    EXPECT_EQ(full["goals_met"], 2);
    EXPECT_EQ(full["verify_state"], "not met");
    EXPECT_EQ(full["verify_line"], "2/3 goals met · nocti did the work");

    // After the third run in a row with a goal not met, the task waits for the owner, with the reason.
    shell.clock += 10;
    shell.run({"tasks", "verify", "T-1"});
    shell.clock += 10;
    const Json third = Json::parse(shell.run({"tasks", "verify", "T-1", "--json"}).out);
    EXPECT_EQ(third["result"], "not met");
    EXPECT_EQ(third["met"], 2);
    EXPECT_EQ(third["total"], 3);
    EXPECT_EQ(third["verifier"], "phee");
    EXPECT_EQ(third["not_met_streak"], 3);
    EXPECT_EQ(third["needs_owner"], true);
    const Json needs = Json::parse(shell.run({"tasks", "needs", "--json"}).out);
    ASSERT_EQ(needs.size(), 1U);
    EXPECT_EQ(needs[0]["kind"], "verify");
    EXPECT_EQ(needs[0]["reason"], "goal 2: no test covers it");

    // A run with no valid verdict is a failed check, never "met".
    shell.clock += 10;
    shell.verifierAnswer.status = 1;
    run = shell.run({"tasks", "verify", "T-1"});
    EXPECT_EQ(run.status, 1);
    EXPECT_EQ(run.out, "T-1: the check failed: the verifier ended with the exit status 1\n");
    EXPECT_NE(shell.run({"tasks", "show", "T-1"})
                  .out.find("           check failed: the verifier ended with the exit status 1"),
              std::string::npos);
    // Every goal met: the exit status 0.
    shell.clock += 10;
    shell.verifierAnswer.status = 0;
    shell.verifierAnswer.output =
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}, {"goal": 2, "verdict": "met"},
        {"goal": 3, "verdict": "met"}]})";
    run = shell.run({"tasks", "verify", "T-1"});
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.out, "T-1: 3 of 3 goals met, checked on the account of phee\n");
    EXPECT_EQ(shell.run({"tasks", "needs"}).out, "nothing waits for the owner\n");

    // The verifier is opt-in: a task that left it is not checked.
    EXPECT_EQ(shell.run({"tasks", "verify", "T-1", "off"}).status, 0);
    const std::size_t runs = shell.verifierRuns.size();
    run = shell.run({"tasks", "verify", "T-1"});
    EXPECT_EQ(run.status, 1);
    EXPECT_NE(run.err.find("T-1 did not opt in to the verifier"), std::string::npos) << run.err;
    EXPECT_EQ(shell.verifierRuns.size(), runs);
    EXPECT_EQ(Json::parse(shell.run({"tasks", "verify", "T-1", "on", "--json"}).out)["verify"], true);
    EXPECT_EQ(shell.run({"tasks", "verify", "T-1", "maybe"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "verify"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "goal", "T-1"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "goal", "T-9", "x"}).status, 1);
    // A goal has 500 bytes at most, and a task 10 goals.
    EXPECT_EQ(shell.run({"tasks", "goal", "T-1", std::string(500, 'g')}).out, "T-1: 4 goals\n");
    const Outcome longGoal = shell.run({"tasks", "goal", "T-1", std::string(501, 'g')});
    EXPECT_EQ(longGoal.status, 2);
    EXPECT_NE(longGoal.err.find("a goal has 500 bytes at most"), std::string::npos);
    for (int i = 5; i <= 10; ++i)
        EXPECT_EQ(shell.run({"tasks", "goal", "T-1", "goal " + std::to_string(i)}).status, 0);
    const Outcome eleventh = shell.run({"tasks", "goal", "T-1", "one too many"});
    EXPECT_EQ(eleventh.status, 1);
    EXPECT_NE(eleventh.err.find("T-1 has 10 goals already"), std::string::npos);
}

TEST(Cli, WrongCommandLinesSayWhy)
{
    Shell shell;
    for (const auto& args : std::vector<std::vector<std::string>>{{"tasks", "fly"},
                                                                  {"tasks", "add"},
                                                                  {"tasks", "show"},
                                                                  {"tasks", "show", "soon"},
                                                                  {"tasks", "route", "T-1"},
                                                                  {"tasks", "give", "T-1", "Not A Bot"},
                                                                  {"tasks", "add", "--big", "--small", "x"},
                                                                  {"tasks", "list", "--loud"},
                                                                  {"check", "/tmp"},
                                                                  {"check", "/tmp", "gemini"},
                                                                  {"usage", "record"},
                                                                  {"usage", "show", "--bot", "phee", "--loud"},
                                                                  {"usage", "fly", "--bot", "phee"},
                                                                  {"cooldown"},
                                                                  {"cooldown", "--bot", "phee", "--seconds", "5"},
                                                                  {"status", "now"}}) {
        const Outcome run = shell.run(args);
        EXPECT_EQ(run.status, 2) << args[0] << " " << (args.size() > 1 ? args[1] : "");
        EXPECT_TRUE(run.err.starts_with("nocti " + args[0] + ": ")) << run.err;
        EXPECT_EQ(run.out, "");
    }
    // A wrong verb makes no file.
    Shell fresh;
    EXPECT_EQ(fresh.run({"tasks", "fly"}).status, 2);
    EXPECT_FALSE(std::filesystem::exists(fresh.file("tasks.db")));
    const Outcome missing = shell.run({"tasks", "show", "T-9"});
    EXPECT_EQ(missing.status, 1);
    EXPECT_EQ(missing.err, "nocti tasks: T-9 is not in the task list\n");
}

TEST(Cli, Check)
{
    Shell shell;
    shell.write("pw/workspace/workspace.repos", "");
    shell.write("pw/workspace/.claude/settings.json", "{}");
    shell.dir("pw/Afterglow");
    Outcome run = shell.run({"check", shell.file("pw/workspace"), "claude"});
    EXPECT_EQ(run.status, 0);
    EXPECT_TRUE(
        run.out.starts_with("✓ inside the phosphor-works folder\n✓ the workspace checkout\n"
                            "✓ .claude/settings.json exists\nok: "))
        << run.out;
    run = shell.run({"check", shell.file("pw/workspace"), "agy"});
    EXPECT_EQ(run.status, 1);
    EXPECT_EQ(run.out, "✓ inside the phosphor-works folder\n✓ the workspace checkout\nno .agents setup\n");
    run = shell.run({"check", shell.file("pw/Afterglow"), "claude", "--json"});
    EXPECT_EQ(run.status, 1);
    EXPECT_FALSE(Json::parse(run.out)["ok"]);
    EXPECT_EQ(shell.run({"check", shell.file("pw/workspace"), "claude", "--root", shell.file("elsewhere")}).status, 1);
    const Json passed = Json::parse(shell.run({"check", shell.file("pw/workspace"), "claude", "--json"}).out);
    EXPECT_EQ(passed["passed"].size(), 3U);
    EXPECT_TRUE(passed["warnings"].empty());
}

TEST(Cli, CheckWithABotReadsItsConfigurationDirectoryAndItsUsage)
{
    Shell shell;
    shell.write("pw/workspace/workspace.repos", "");
    shell.write("pw/workspace/.claude/settings.json", "{}");
    const std::string workspace = shell.file("pw/workspace");
    {
        TaskList list(shell.file("tasks.db"));
        list.registerBot(
            {"phee", "claude-2", "claude", "", "", shell.dir("state/phee"), 0, {}, 0, "/home/o/.claude-phee"});
        list.registerBot({"nocti", "claude-1", "claude", "", "", shell.dir("state/nocti"), 0, {}, 0, {}});
        Usage usage;
        usage.fiveHour = UsageWindow{41, Now + 5000, Now - 60};
        usage.sevenDay = UsageWindow{88, Now + 90000, Now - 60};
        writeUsage(usagePath(shell.file("state/phee")), usage);
    }
    // The configuration directory of the command is the bot's: a line for it, and a warning for the usage.
    shell.variables["CLAUDE_CONFIG_DIR"] = "/home/o/.claude-phee/";
    Outcome run = shell.run({"check", workspace, "claude", "--bot", "phee"});
    EXPECT_EQ(run.status, 0) << run.err;
    EXPECT_NE(run.out.find("✓ CLAUDE_CONFIG_DIR is the one of phee\n▲ claude-2 7d at 88%, stop at 95%\nok: "),
              std::string::npos)
        << run.out;
    // Another directory: the session would run on the account of another bot.
    shell.variables["CLAUDE_CONFIG_DIR"] = "/home/o/.claude-nocti";
    run = shell.run({"check", workspace, "claude", "--bot", "phee"});
    EXPECT_EQ(run.status, 1);
    EXPECT_TRUE(
        run.out.ends_with("CLAUDE_CONFIG_DIR is /home/o/.claude-nocti, not the one of phee (/home/o/.claude-phee)\n"))
        << run.out;
    // A bot with no recorded directory passes with a warning. A bot that the list does not know fails.
    run = shell.run({"check", workspace, "claude", "--bot", "nocti"});
    EXPECT_EQ(run.status, 0);
    EXPECT_NE(run.out.find("▲ no CLAUDE_CONFIG_DIR of nocti is known before its first session"), std::string::npos);
    run = shell.run({"check", workspace, "claude", "--bot", "aster"});
    EXPECT_EQ(run.status, 1);
    EXPECT_TRUE(run.out.ends_with("aster is no bot of the task list\n")) << run.out;
}

namespace {

/// The cells of @p line in a terminal: each UTF-8 character one cell (the text of these tests has no wide one).
std::size_t cellsOf(const std::string& line)
{
    std::size_t cells = 0;
    for (const char c : line)
        cells += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    return cells;
}

std::vector<std::string> linesOf(const std::string& text)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    for (std::size_t end = text.find('\n'); end != std::string::npos; end = text.find('\n', start)) {
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

} // namespace

TEST(Cli, ShowPutsTheGoalsBesideTheFieldsInAWideTerminal)
{
    Shell shell;
    shell.run({"tasks", "add",     "--verify", "--small", "check", "the", "rebuild", "of",
               "the",   "example", "package,", "and",     "fail",  "the", "job",     "when",
               "the",   "rebuild", "fails",    "on",      "any",   "of",  "its",     "targets"});
    shell.run({"tasks", "goal", "T-1", "the job fails when the rebuild fails"});
    shell.run({"tasks", "goal", "T-1", "a green rebuild still passes"});
    const std::string narrow = shell.run({"tasks", "show", "T-1"}).out;
    // Below 88 cells, the text is one column, as with no width, with each line wrapped to the width.
    const std::string column = shell.run({"tasks", "show", "T-1", "--width", "80"}).out;
    EXPECT_NE(column.find("request    check the rebuild of the example package, and fail the job when the\n"
                          "           rebuild fails on any of its targets\n"),
              std::string::npos)
        << column;
    EXPECT_NE(narrow.find("and fail the job when the rebuild fails on any of its targets\n"), std::string::npos)
        << narrow;
    const std::string thin = shell.run({"tasks", "show", "T-1", "--width", "24"}).out;
    EXPECT_NE(thin.find("\ngoals      verifier: on\n"), std::string::npos) << thin;
    std::size_t from = 0;
    for (std::size_t end = thin.find('\n'); end != std::string::npos; from = end + 1, end = thin.find('\n', from))
        EXPECT_LE(std::count_if(thin.begin() + std::ptrdiff_t(from), thin.begin() + std::ptrdiff_t(end),
                                [](char c) {
                                    return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
                                }),
                  24)
            << thin.substr(from, end - from);
    EXPECT_NE(narrow.find("\ngoals      verifier: on for this task\n"), std::string::npos) << narrow;

    const std::string wide = shell.run({"tasks", "show", "T-1", "--width", "100"}).out;
    const auto lines = linesOf(wide);
    ASSERT_FALSE(lines.empty());
    for (const auto& line : lines)
        EXPECT_LE(cellsOf(line), 100U) << line;
    // The first line has the task at the left and the goals at the right, at cell 52 (48 cells and the gap).
    EXPECT_TRUE(lines[0].starts_with("task       T-1  open")) << wide;
    const std::size_t goals = lines[0].find("goals      verifier: on for this task");
    ASSERT_NE(goals, std::string::npos) << wide;
    EXPECT_EQ(cellsOf(lines[0].substr(0, goals)), 52U);
    // The request wraps under its value, inside the left column.
    EXPECT_TRUE(lines[1].starts_with("request    check the rebuild")) << wide;
    EXPECT_TRUE(lines[2].starts_with("           ")) << wide;
    EXPECT_NE(wide.find("  open     the job fails when the rebuild fails"), std::string::npos) << wide;
    EXPECT_EQ(wide.find('\x1b'), std::string::npos);

    // A width out of range is a usage error, and the options are only for show.
    EXPECT_EQ(shell.run({"tasks", "show", "T-1", "--width", "5"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "show", "T-1", "--width", "wide"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "list", "--color"}).status, 2);
}

TEST(Cli, WideShowKeepsEachColumnInsideItsCells)
{
    Shell shell;
    const std::string token(60, 'x');
    // A long word, a word with a combining mark, and a byte that is not UTF-8.
    shell.run({"tasks", "add", "--verify", "check", token, "and", "the", "café", "build", "\xff", "passes"});
    shell.run({"tasks", "goal", "T-1", "测试通过 ✅ in every target of the build of the package"});
    shell.run(
        {"tasks", "goal", "T-1", "the long goal wraps under its text and never runs into the edge of the column"});
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.registerBot({"nocti", "an-account-with-a-long-name-for-the-event", "claude", "", "", "", 0, {}, 0, {}});
        list.claim(1, "nocti", "an-account-with-a-long-name-for-the-event");
    }
    constexpr std::size_t Width = 100;
    constexpr std::size_t LeftWidth = (Width - 4) / 2;
    const std::string wide = shell.run({"tasks", "show", "T-1", "--width", std::to_string(Width)}).out;
    const auto lines = linesOf(wide);
    ASSERT_FALSE(lines.empty());
    bool cutToken = false;
    bool goalHang = false;
    bool eventHang = false;
    for (const auto& line : lines) {
        // The cells of the line, each as its text.
        std::vector<std::string> cells;
        for (const auto& cell : textCells(line)) {
            if (cell.cells == 0 && !cells.empty())
                cells.back() += cell.text;
            for (int i = 0; i < cell.cells; ++i)
                cells.push_back(i == 0 ? cell.text : std::string());
        }
        EXPECT_LE(cells.size(), Width) << line;
        std::string left;
        std::string right;
        for (std::size_t i = 0; i < cells.size(); ++i)
            (i < LeftWidth ? left : right) += cells[i];
        if (cells.size() > LeftWidth) {
            // The gap, then the right column at cell LeftWidth + 4.
            EXPECT_TRUE(right.starts_with("    ")) << line;
            goalHang = goalHang || (right.substr(4).starts_with("           ") && right[15] != ' ');
        }
        cutToken =
            cutToken || (left.find(std::string(30, 'x')) != std::string::npos && left.find(token) == std::string::npos);
        eventHang = eventHang
            || (left.starts_with("         ") && left[9] != ' ' && left.find("long-name") != std::string::npos);
    }
    // The first line has the goals at cell LeftWidth + 4.
    const auto first = textCells(lines[0]);
    std::size_t at = 0;
    std::size_t index = 0;
    for (; index < first.size() && first[index].text != "g"; ++index)
        at += std::size_t(first[index].cells);
    EXPECT_EQ(at, LeftWidth + 4) << lines[0];
    EXPECT_TRUE(cutToken) << wide;
    EXPECT_TRUE(goalHang) << wide;
    EXPECT_TRUE(eventHang) << wide;
    EXPECT_NE(wide.find("测试通过 ✅"), std::string::npos) << wide;
    EXPECT_NE(wide.find("café"), std::string::npos) << wide;
    EXPECT_EQ(wide.find('\xff'), std::string::npos) << wide;

    // Under 88 cells, --color colors the text of one column, and a wrapped line keeps its color.
    const std::string narrow = shell.run({"tasks", "show", "T-1", "--width", "80", "--color"}).out;
    EXPECT_NE(narrow.find("\n           \x1b[90mof the bot of the task yet"), std::string::npos) << narrow;
    EXPECT_NE(narrow.find("\x1b[1mT-1\x1b[0m"), std::string::npos) << narrow;
    // --json takes neither option.
    EXPECT_EQ(shell.run({"tasks", "show", "T-1", "--json", "--width", "100"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "show", "T-1", "--json", "--color"}).status, 2);
}

TEST(Cli, ColorsAreOnlyThereWithTheColorOption)
{
    Shell shell;
    shell.write("pw/workspace/workspace.repos", "");
    shell.write("pw/workspace/.claude/settings.json", "{}");
    {
        TaskList list(shell.file("tasks.db"));
        list.registerBot({"phee", "claude-2", "claude", "worker", "", shell.dir("state/phee"), 0, {}, 0, "/c/phee"});
    }
    // A request that holds a sequence of its own: the colored text has it as a space, never as ESC.
    shell.run({"tasks", "add", "--verify", "the", "build\x1b[31m", "passes"});
    shell.run({"tasks", "goal", "T-1", "no warning"});
    const std::string plain = shell.run({"tasks", "show", "T-1"}).out;
    const std::string colored = shell.run({"tasks", "show", "T-1", "--color"}).out;
    EXPECT_NE(colored.find("\x1b[90mtask       \x1b[0m\x1b[1mT-1\x1b[0m  \x1b[90mopen\x1b[0m"), std::string::npos)
        << colored;
    EXPECT_NE(colored.find("  \x1b[90mopen     \x1b[0mno warning"), std::string::npos) << colored;
    EXPECT_NE(colored.find("build [31m passes"), std::string::npos) << colored;
    EXPECT_EQ(colored.find("build\x1b[31m"), std::string::npos);
    // The wide text has colors too.
    EXPECT_NE(shell.run({"tasks", "show", "T-1", "--color", "--width", "120"}).out.find("\x1b[1mT-1\x1b[0m"),
              std::string::npos);
    // Without the option, the text is as the task has it.
    EXPECT_NE(plain.find("build\x1b[31m passes"), std::string::npos);

    const std::string config = shell.run({"config", "phee", "--color"}).out;
    EXPECT_NE(config.find("\x1b[90mroles       \x1b[0mworker\n"), std::string::npos) << config;
    EXPECT_EQ(shell.run({"config", "phee"}).out.find('\x1b'), std::string::npos);

    const std::string workspace = shell.file("pw/workspace");
    const Outcome check = shell.run({"check", workspace, "claude", "--color"});
    EXPECT_EQ(check.status, 0) << check.err;
    EXPECT_NE(check.out.find("\x1b[32m✓\x1b[0m "), std::string::npos) << check.out;
    EXPECT_NE(check.out.find("\x1b[90mok: "), std::string::npos) << check.out;
    EXPECT_EQ(shell.run({"check", workspace, "claude"}).out.find('\x1b'), std::string::npos);
    const Outcome refused = shell.run({"check", shell.dir("elsewhere"), "claude", "--color"});
    EXPECT_EQ(refused.status, 1);
    EXPECT_TRUE(refused.out.starts_with("\x1b[31m")) << refused.out;
}

TEST(Cli, ConfigPrintsTheRolesTheVerifierAndTheAskRulesOfABot)
{
    Shell shell;
    {
        TaskList list(shell.file("tasks.db"));
        list.registerBot({"phee", "claude-2", "claude", "worker", "", shell.dir("state/phee"), 0, {}, 0, "/c/phee"});
        list.registerBot({"nocti", "claude-1", "claude", "", "", shell.dir("state/nocti"), 0, {}, 0, "/c/nocti"});
    }
    shell.write("rules.json", R"([{"pattern": "^make deploy", "reason": "a deploy: ask first"},
                                 {"pattern": "^git tag -l", "reason": "a list of tags", "action": "pass"}])");
    const Outcome run = shell.run({"config", "phee", "--rules", shell.file("rules.json")});
    EXPECT_EQ(run.status, 0) << run.err;
    for (const char* line : {"bot         phee · claude-2 · claude\n", "roles       worker\n", "config dir  /c/phee\n",
                             "reviewer    a subagent on the account of the bot\n",
                             "verifier    opt-in for each task · Claude in print mode on claude-1 (nocti)\n",
                             "ask before  a deploy · a tag · ",
                             "no ask      a list of tags · a merge · "
                             "git push --force-with-lease\n"})
        EXPECT_NE(run.out.find(line), std::string::npos) << line << "\n" << run.out;
    // --width wraps a long value under the column of the values, and keeps each line within the width.
    const Outcome narrow = shell.run({"config", "phee", "--rules", shell.file("rules.json"), "--width", "40"});
    EXPECT_EQ(narrow.status, 0) << narrow.err;
    EXPECT_NE(narrow.out.find("verifier    opt-in for each task ·\n            Claude in print mode on\n"),
              std::string::npos)
        << narrow.out;
    std::size_t start = 0;
    for (std::size_t end = narrow.out.find('\n'); end != std::string::npos;
         start = end + 1, end = narrow.out.find('\n', start))
        // The text has no wide character: a cell is a code point, which no continuation byte starts.
        EXPECT_LE(std::count_if(narrow.out.begin() + std::ptrdiff_t(start), narrow.out.begin() + std::ptrdiff_t(end),
                                [](char c) {
                                    return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
                                }),
                  40)
            << narrow.out.substr(start, end - start);
    // Wide enough, the text of these rules is as without the option.
    EXPECT_EQ(shell.run({"config", "phee", "--width", "1000"}).out, shell.run({"config", "phee"}).out);
    const std::string coloredNarrow = shell.run({"config", "phee", "--width", "40", "--color"}).out;
    EXPECT_NE(coloredNarrow.find("\x1b[90mroles       \x1b[0mworker\n"), std::string::npos) << coloredNarrow;
    EXPECT_EQ(shell.run({"config", "phee", "--width", "19"}).status, 2);
    EXPECT_EQ(shell.run({"config", "aster"}).status, 1);
    EXPECT_EQ(shell.run({"config"}).status, 2);
    EXPECT_EQ(shell.run({"config", "phee", "--rules", shell.file("none.json")}).status, 1);
}

TEST(Cli, TheAskHookReadsTheCallAndPrintsAskOrNothing)
{
    Shell shell;
    const auto call = [](const std::string& command) {
        return Json{{"tool_name", "Bash"}, {"tool_input", {{"command", command}}}, {"cwd", "/w"}}.dump();
    };
    Outcome run = shell.run({"ask-hook"}, call("gh release create v1.0.0"));
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask");
    run = shell.run({"ask-hook"}, call("gh pr merge 70"));
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.out, "");
    EXPECT_EQ(shell.run({"ask-hook"}, "not json").out, "");
    EXPECT_EQ(shell.run({"ask-hook"}, "").status, 0);

    shell.write("rules.json", R"([{"pattern": "^make deploy", "reason": "a deploy"}])");
    run = shell.run({"ask-hook", "--rules", shell.file("rules.json")}, call("make deploy"));
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecisionReason"], "a deploy");
    EXPECT_NE(shell.run({"ask-hook", "--rules", shell.file("rules.json")}, call("git tag v1")).out, "");
    // A rules file that is wrong makes every Bash call ask, and the reason names the file.
    shell.write("bad.json", "[{");
    run = shell.run({"ask-hook", "--rules", shell.file("bad.json")}, call("ls"));
    EXPECT_NE(
        Json::parse(run.out)["hookSpecificOutput"]["permissionDecisionReason"].get<std::string>().find("bad.json"),
        std::string::npos);
    // A value of the wrong type is a wrong file too, not a crash.
    for (const char* wrong :
         {R"([{"pattern": "^make", "reason": 7}])", R"([{"pattern": "^make", "reason": "x", "cwd": 5}])",
          R"([{"pattern": "^make", "reason": "x", "action": null}])", R"({"pattern": "x"})"}) {
        shell.write("typed.json", wrong);
        run = shell.run({"ask-hook", "--rules", shell.file("typed.json")}, call("ls"));
        ASSERT_EQ(run.status, 0) << wrong;
        EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask") << wrong;
    }
    // A hook input with values of other types asks nothing and does not fail.
    EXPECT_EQ(shell.run({"ask-hook"}, R"({"tool_name": 7, "tool_input": {"command": "git tag v1"}})").status, 0);
    EXPECT_EQ(shell.run({"ask-hook"}, R"({"tool_name": "Bash", "tool_input": "git tag v1", "cwd": 3})").out, "");
    // A wrong option never gives the exit status 2, which would block every call: the call asks.
    run = shell.run({"ask-hook", "--rule", "x"}, call("ls"));
    EXPECT_EQ(run.status, 0);
    EXPECT_NE(Json::parse(run.out)["hookSpecificOutput"]["permissionDecisionReason"].get<std::string>().find("--rule"),
              std::string::npos);
    run = shell.run({"ask-hook", "--rules", shell.file("none.json")}, call("ls"));
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask");
}

TEST(Cli, TheAskHookKeepsTheReasonForAViewUntilTheSessionGoesOn)
{
    Shell shell;
    const std::string db = shell.file("tasks.db");
    const auto call = [](const std::string& event, const std::string& command) {
        return Json{{"hook_event_name", event},
                    {"session_id", "session-1"},
                    {"tool_name", "Bash"},
                    {"tool_input", {{"command", command}}},
                    {"cwd", "/w"}}
            .dump();
    };
    const std::vector<std::string> hook = {"ask-hook", "--bot", "phee", "--db", db};
    Outcome run = shell.run(hook, call("PreToolUse", "git tag v1.0.0 && echo " + std::string(400, 'x')));
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask");
    Json needs = Json::parse(shell.run({"tasks", "needs", "--json"}).out);
    ASSERT_EQ(needs.size(), 1U);
    EXPECT_EQ(needs[0]["kind"], "ask");
    EXPECT_EQ(needs[0]["bot"], "phee");
    EXPECT_EQ(needs[0]["session"], "session-1");
    EXPECT_EQ(needs[0]["directory"], "/w");
    EXPECT_EQ(needs[0]["reason"], Json::parse(run.out)["hookSpecificOutput"]["permissionDecisionReason"]);
    // The command is cut: the list keeps a line of it, not a script.
    EXPECT_TRUE(needs[0]["command"].get<std::string>().starts_with("git tag v1.0.0 && echo xxx"));
    EXPECT_EQ(needs[0]["command"].get<std::string>().size(), 300U);
    // Agent Fleet reads the list again.
    ASSERT_FALSE(shell.started.empty());
    EXPECT_EQ(shell.started.back(), (std::vector<std::string>{"aglow", "run", "agent-fleet", "refresh"}));
    EXPECT_EQ(Json::parse(shell.run({"status", "--json"}).out)["needs"][0]["kind"], "ask");
    EXPECT_NE(shell.run({"status"}).out.find("\nneeds you "), std::string::npos);

    // The call ran (PostToolUse), or the session stopped (Stop): the record closes, and the hook says nothing.
    run = shell.run(hook, call("PostToolUse", "git tag v1.0.0"));
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.out, "");
    EXPECT_EQ(shell.run({"tasks", "needs"}).out, "nothing waits for the owner\n");
    // A call of another event never asks, also for a command that a rule matches.
    EXPECT_EQ(shell.run(hook, call("Stop", "git tag v2")).out, "");
    EXPECT_EQ(shell.run({"tasks", "needs"}).out, "nothing waits for the owner\n");

    // The next call of the session that asks nothing closes the record too.
    shell.run(hook, call("PreToolUse", "gh release create v1"));
    ASSERT_EQ(Json::parse(shell.run({"tasks", "needs", "--json"}).out).size(), 1U);
    const std::size_t refreshes = shell.started.size();
    EXPECT_EQ(shell.run(hook, call("PreToolUse", "ls")).out, "");
    EXPECT_EQ(shell.run({"tasks", "needs"}).out, "nothing waits for the owner\n");
    EXPECT_EQ(shell.started.size(), refreshes + 1);
    // A call that changes nothing of the list tells Agent Fleet nothing.
    shell.run(hook, call("PreToolUse", "ls"));
    EXPECT_EQ(shell.started.size(), refreshes + 1);

    // A client that names its calls (`tool_use_id`): the session can wait at one call while its other calls
    // and its subagents go on, so only the call itself, or the end of the turn, closes the record.
    const auto named = [](const std::string& event, const std::string& id, const std::string& command) {
        return Json{{"hook_event_name", event},
                    {"session_id", "session-2"},
                    {"tool_use_id", id},
                    {"tool_name", "Bash"},
                    {"tool_input", {{"command", command}}},
                    {"cwd", "/w"}}
            .dump();
    };
    const auto waiting = [&] {
        return Json::parse(shell.run({"tasks", "needs", "--json"}).out);
    };
    shell.run(hook, named("PreToolUse", "call-1", "git tag v2.0.0"));
    ASSERT_EQ(waiting().size(), 1U);
    EXPECT_EQ(waiting()[0]["call"], "call-1");
    shell.run(hook, named("PreToolUse", "call-2", "ls"));
    shell.run(hook, named("PostToolUse", "call-2", "ls"));
    EXPECT_EQ(waiting().size(), 1U) << "another call of the session closes nothing";
    shell.run(hook, named("PreToolUse", "call-3", "gh release create v2.0.0"));
    EXPECT_EQ(waiting().size(), 2U);
    shell.run(hook, named("PostToolUse", "call-1", "git tag v2.0.0"));
    ASSERT_EQ(waiting().size(), 1U);
    EXPECT_EQ(waiting()[0]["call"], "call-3");
    // A call that failed closes its own record only.
    shell.run(hook, named("PreToolUse", "call-4", "git tag v3.0.0"));
    shell.run(hook, named("PostToolUseFailure", "call-4", "git tag v3.0.0"));
    ASSERT_EQ(waiting().size(), 1U);
    EXPECT_EQ(waiting()[0]["call"], "call-3");
    // The owner denied call-3: no PostToolUse comes, and the end of the turn closes the record.
    shell.run(hook, Json{{"hook_event_name", "Stop"}, {"session_id", "session-2"}}.dump());
    EXPECT_TRUE(waiting().empty());

    // A subagent runs in the session of its parent, and its events have its `agent_id`. It can wait at a call
    // while the turn of the parent ends, so the Stop of the parent does not close its record.
    const auto ofAgent = [](const std::string& event, const std::string& agent, const std::string& id,
                            const std::string& command) {
        Json input = {{"hook_event_name", event}, {"session_id", "session-2"}, {"cwd", "/w"}};
        if (!agent.empty()) {
            input["agent_id"] = agent;
            input["agent_type"] = "general-purpose";
        }
        if (!id.empty()) {
            input["tool_use_id"] = id;
            input["tool_name"] = "Bash";
            input["tool_input"] = {{"command", command}};
        }
        return input.dump();
    };
    shell.run(hook, ofAgent("PreToolUse", "agent-a", "call-a", "git tag v4.0.0"));
    shell.run(hook, ofAgent("PreToolUse", "agent-b", "call-b", "gh release create v4.0.0"));
    shell.run(hook, ofAgent("PreToolUse", "", "call-m", "git push --force origin main"));
    ASSERT_EQ(waiting().size(), 3U);
    EXPECT_EQ(waiting()[0]["agent"], "agent-a");
    EXPECT_EQ(waiting()[2]["agent"], "");
    // The turn of the main agent ends: only the record of the main agent closes.
    shell.run(hook, ofAgent("Stop", "", "", ""));
    ASSERT_EQ(waiting().size(), 2U);
    EXPECT_EQ(waiting()[0]["call"], "call-a");
    EXPECT_EQ(waiting()[1]["call"], "call-b");
    // The call of a subagent ends: its own record closes. The end of the other subagent closes that one's.
    shell.run(hook, ofAgent("PostToolUse", "agent-a", "call-a", "git tag v4.0.0"));
    ASSERT_EQ(waiting().size(), 1U);
    EXPECT_EQ(waiting()[0]["agent"], "agent-b");
    shell.run(hook, ofAgent("SubagentStop", "agent-a", "", ""));
    EXPECT_EQ(waiting().size(), 1U) << "the end of another subagent closes nothing of this one";
    shell.run(hook, ofAgent("SubagentStop", "agent-b", "", ""));
    EXPECT_TRUE(waiting().empty());
    // The end of the session closes every record of it, of each agent, and none of another session.
    shell.run(hook, ofAgent("PreToolUse", "agent-a", "call-c", "git tag v5.0.0"));
    shell.run(hook, ofAgent("PreToolUse", "", "call-d", "git tag v6.0.0"));
    shell.run(hook,
              Json{{"hook_event_name", "PreToolUse"},
                   {"session_id", "session-9"},
                   {"tool_use_id", "call-z"},
                   {"tool_name", "Bash"},
                   {"tool_input", {{"command", "git tag v7.0.0"}}}}
                  .dump());
    ASSERT_EQ(waiting().size(), 3U);
    shell.run(hook, Json{{"hook_event_name", "SessionEnd"}, {"session_id", "session-2"}, {"reason", "other"}}.dump());
    ASSERT_EQ(waiting().size(), 1U);
    EXPECT_EQ(waiting()[0]["session"], "session-9");
    // Each other event that has the id of a call closes the record of that call.
    shell.run(hook,
              Json{{"hook_event_name", "PermissionDenied"},
                   {"session_id", "session-9"},
                   {"tool_use_id", "call-z"},
                   {"tool_name", "Bash"}}
                  .dump());
    EXPECT_TRUE(waiting().empty());

    // A SubagentStop that names no subagent closes nothing: the main agent can still wait at its own call.
    shell.run(hook, ofAgent("PreToolUse", "", "call-n", "git tag v8.0.0"));
    shell.run(hook, ofAgent("SubagentStop", "", "", ""));
    ASSERT_EQ(waiting().size(), 1U);
    // A client that gives no id of a call: a call of a subagent that asks nothing says that the subagent went
    // on, and nothing of the main agent.
    shell.run(hook,
              Json{{"hook_event_name", "PreToolUse"},
                   {"session_id", "session-2"},
                   {"agent_id", "agent-a"},
                   {"tool_name", "Bash"},
                   {"tool_input", {{"command", "ls"}}}}
                  .dump());
    ASSERT_EQ(waiting().size(), 1U);
    EXPECT_EQ(waiting()[0]["call"], "call-n");
    shell.run(hook, ofAgent("Stop", "", "", ""));
    EXPECT_TRUE(waiting().empty());

    // Without --bot, and without the id of the session, the hook keeps nothing.
    shell.run({"ask-hook", "--db", db}, call("PreToolUse", "git tag v3"));
    run = shell.run(hook, Json{{"tool_name", "Bash"}, {"tool_input", {{"command", "git tag v3"}}}}.dump());
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask");
    EXPECT_EQ(shell.run({"tasks", "needs"}).out, "nothing waits for the owner\n");
    // A list that cannot open does not change the answer of the hook.
    shell.write("a-file", "x");
    run = shell.run({"ask-hook", "--bot", "phee", "--db", shell.file("a-file/tasks.db")},
                    call("PreToolUse", "git tag v4"));
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask");
    // A wrong id of a bot makes every call ask, as every wrong option does.
    run = shell.run({"ask-hook", "--bot", "Not A Bot", "--db", db}, call("PreToolUse", "ls"));
    EXPECT_EQ(Json::parse(run.out)["hookSpecificOutput"]["permissionDecision"], "ask");
}

TEST(Cli, UsageRecordAndTheCooldown)
{
    Shell shell;
    const std::string line = Json{{"context_window", {{"used_percentage", 40}}},
                                  {"rate_limits",
                                   {{"five_hour", {{"used_percentage", 96}, {"resets_at", Now + 1800}}},
                                    {"seven_day", {{"used_percentage", 50}, {"resets_at", Now + 400000}}}}}}
                                 .dump();
    Outcome run = shell.run({"usage", "record", "--bot", "phee"}, line);
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.out, ""); // a status line script must stay silent
    EXPECT_EQ(shell.run({"usage", "record", "--bot", "phee"}, "").status, 0);
    // The same reading a moment later does not write the file again. After a minute it does, for the age.
    shell.clock = Now + 30;
    shell.run({"usage", "record", "--bot", "phee"}, line);
    Usage kept = readUsage(shell.file("state/phee/usage.json"));
    ASSERT_TRUE(kept.fiveHour);
    EXPECT_EQ(kept.fiveHour->at, Now);
    shell.clock = Now + 70;
    shell.run({"usage", "record", "--bot", "phee"}, line);
    kept = readUsage(shell.file("state/phee/usage.json"));
    ASSERT_TRUE(kept.fiveHour);
    EXPECT_EQ(kept.fiveHour->at, Now + 70);
    shell.clock = Now + 70 + 120;
    EXPECT_EQ(shell.run({"usage", "show", "--bot", "phee"}).out,
              "phee: 5h 96% (2m old), 7d 50% (2m old), context 40% (2m old)\n"
              "pacing: pause (max 0 subagents): 5h quota at 96%\n");
    const Json shownJson = Json::parse(shell.run({"usage", "show", "--bot", "phee", "--json"}).out);
    EXPECT_EQ(shownJson["five_hour"]["used"], 96);
    EXPECT_EQ(shownJson["pacing"]["level"], "pause");
    EXPECT_EQ(shownJson["pacing"]["max_subagents"], 0);
    EXPECT_EQ(shell.run({"usage", "show", "--bot", "nobody"}).out, "nobody: 5h unknown, 7d unknown, context unknown\n");
    EXPECT_EQ(Json::parse(shell.run({"usage", "show", "--bot", "nobody", "--json"}).out)["pacing"]["level"], "normal");
    EXPECT_EQ(shell.run({"usage", "record", "--bot", "Bad Id"}, line).status, 2);

    // The StopFailure hook: the cooldown lasts until the full window resets.
    shell.started.clear();
    run = shell.run({"cooldown", "--bot", "phee"}, R"({"hook_event_name": "StopFailure"})");
    EXPECT_EQ(run.status, 0) << run.err;
    {
        // With the clock of the run: the notice of a cooldown goes when the cooldown ends.
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        EXPECT_EQ(list.bot("phee")->cooldownUntil, Now + 1800);
        EXPECT_EQ(list.notices().size(), 1U);
    }
    EXPECT_EQ(shell.started.size(), 1U);
    // A bot with no reading cools down for the fallback.
    shell.run({"cooldown", "--bot", "nocti", "--seconds", "600"});
    EXPECT_EQ(shell.run({"cooldown", "--bot", "phee", "--clear"}).out, "phee: no cooldown\n");
    TaskList list(shell.file("tasks.db"));
    EXPECT_EQ(list.bot("phee")->cooldownUntil, 0);
    EXPECT_EQ(list.bot("nocti")->cooldownUntil, shell.clock + 600);
}

TEST(Cli, AReadingBelowTheLimitEndsTheCooldown)
{
    // An account that gives the seven-day window only. The provider resets it early and keeps its reset time.
    Shell shell;
    const std::int64_t reset = Now + 6 * 86400;
    const auto record = [&](double used) {
        return shell.run(
            {"usage", "record", "--bot", "nocti"},
            Json{{"rate_limits", {{"seven_day", {{"used_percentage", used}, {"resets_at", reset}}}}}}.dump());
    };
    const auto until = [&] {
        return TaskList(shell.file("tasks.db")).bot("nocti")->cooldownUntil;
    };
    record(99);
    EXPECT_FALSE(std::filesystem::exists(shell.file("tasks.db"))) << "a status line makes no list";
    EXPECT_EQ(shell.run({"cooldown", "--bot", "nocti"}).out,
              "nocti: cooldown until " + dayClockText(reset, Now) + "\n");
    ASSERT_EQ(until(), reset);
    // Still full, two days later, with a new value.
    shell.clock = Now + 2 * 86400;
    record(98);
    EXPECT_EQ(until(), reset);
    shell.started.clear();
    const Outcome run = record(18);
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.out, "");
    EXPECT_EQ(until(), 0);
    EXPECT_EQ(shell.started.size(), 1U) << "Agent Fleet reads the list again";
}

TEST(Cli, AReadingOfTheLastAnswerDoesNotEndTheCooldown)
{
    Shell shell;
    const auto record = [&](double used) {
        shell.run(
            {"usage", "record", "--bot", "nocti"},
            Json{{"rate_limits", {{"five_hour", {{"used_percentage", used}, {"resets_at", Now + 9000}}}}}}.dump());
    };
    const auto until = [&] {
        return TaskList(shell.file("tasks.db")).bot("nocti")->cooldownUntil;
    };
    record(40);
    shell.run({"cooldown", "--bot", "nocti"});
    ASSERT_EQ(until(), Now + 9000);
    // Just after the error, also with a new value.
    shell.clock = Now + 60;
    record(41);
    EXPECT_EQ(until(), Now + 9000);
    // Later the status line repeats the value.
    shell.clock = Now + 1000;
    record(41);
    EXPECT_EQ(until(), Now + 9000);
    record(42);
    EXPECT_EQ(until(), 0);
}

TEST(Cli, TheRepeatedReadingOfAnIdleSessionDoesNotEndTheCooldown)
{
    Shell shell;
    const auto record = [&](const std::string& session, double used) {
        const Json window = {{"used_percentage", used}, {"resets_at", Now + 500000}};
        shell.run({"usage", "record", "--bot", "nocti"},
                  Json{{"session_id", session}, {"rate_limits", {{"seven_day", window}}}}.dump());
    };
    const auto until = [&] {
        return TaskList(shell.file("tasks.db")).bot("nocti")->cooldownUntil;
    };
    record("idle", 85);
    shell.clock = Now + 60;
    record("worker", 99);
    // The older answer of the idle session does not hide that the window is full.
    shell.clock = Now + 130;
    record("idle", 85);
    shell.run({"cooldown", "--bot", "nocti"});
    ASSERT_EQ(until(), Now + 500000);
    // Below the limit and another value than the file has, but the session got no answer since.
    shell.clock = Now + 5000;
    record("idle", 85);
    EXPECT_EQ(until(), Now + 500000);
    record("worker", 99);
    record("idle", 18);
    EXPECT_EQ(until(), 0);
}

TEST(Cli, AnAnswerThatDidNotReachTheListCountsAtTheNextWrite)
{
    Shell shell;
    const std::string line =
        Json{{"rate_limits", {{"seven_day", {{"used_percentage", 18}, {"resets_at", Now + 500000}}}}}}.dump();
    shell.run({"cooldown", "--bot", "nocti"});
    shell.clock = Now + 1000;
    // Another task list stands for one that is busy.
    shell.run({"usage", "record", "--bot", "nocti", "--db", shell.file("other.db")}, line);
    shell.clock = Now + 1061;
    shell.run({"usage", "record", "--bot", "nocti"}, line);
    EXPECT_EQ(TaskList(shell.file("tasks.db")).bot("nocti")->cooldownUntil, 0);
}

TEST(Cli, TheRefreshCanBeTurnedOff)
{
    Shell shell;
    shell.refresh = false;
    shell.run({"tasks", "add", "a task"});
    shell.run({"cooldown", "--bot", "phee"});
    EXPECT_TRUE(shell.started.empty());
    shell.refresh = true;
    shell.run({"tasks", "cancel", "T-1"});
    EXPECT_EQ(shell.started.size(), 1U);
}

TEST(Cli, StatusPrintsTextOrJson)
{
    Shell shell;
    shell.run({"tasks", "add", "a task"});
    shell.started.clear();
    Outcome run = shell.run({"status", "--root", "/pw"});
    EXPECT_EQ(run.status, 0);
    EXPECT_NE(run.out.find("tasks     1 active · 1 open · 0 done today\n"), std::string::npos) << run.out;
    ASSERT_EQ(shell.started.size(), 3U);
    EXPECT_EQ(shell.started[0][0], "/pw/workspace/tools/run-slot");
    // The root of the list's settings, when no option names one.
    shell.run({"tasks", "set", "work-root", "/elsewhere"});
    shell.started.clear();
    run = shell.run({"status", "--json"});
    EXPECT_EQ(Json::parse(run.out)["counts"]["open"], 1);
    ASSERT_EQ(shell.started.size(), 3U);
    EXPECT_EQ(shell.started[0][0], "/elsewhere/workspace/tools/run-slot");
}

namespace {

/// The tools of a fleet command, by the last part of the path of each one.
std::vector<std::string> toolsOf(const Shell& shell)
{
    std::vector<std::string> names;
    for (const auto& argv : shell.started)
        names.push_back(std::filesystem::path(argv[0]).filename().string());
    return names;
}

} // namespace

TEST(Cli, FleetPrintsTheRowsOfAgentFleetAsOneLineOfJson)
{
    Shell shell;
    shell.answers["run-slot"] =
        R"({"slots": [{"slot": 1, "state": "held", "holder": "nocti", "since": 1797399000, "command": ["ctest"]},
                      {"slot": 2, "state": "free"}], "waiters": []})";
    shell.answers["pr-wait"] =
        R"({"runs": [{"prs": [{"pr": "workspace#70", "owner": "phosphorworks", "repo": "workspace", "number": 70,
                               "result": "failed", "checks_passed": 6, "checks_total": 7}]}]})";
    shell.answers["afterglow"] = R"([{"name": "7", "agent": true, "created": 1797396400, "used": 1797400000}])";
    shell.run({"tasks", "add", "check the OBS rebuild"});
    shell.started.clear();

    // Each command starts only the tools that its rows need, so that it ends inside the 5 seconds of Agent Fleet.
    const Outcome bots = shell.run({"fleet", "bots", "--root", "/pw"});
    EXPECT_EQ(bots.status, 0) << bots.err;
    EXPECT_EQ(bots.out.find('\n'), bots.out.size() - 1);
    EXPECT_TRUE(Json::parse(bots.out)["rows"].empty());
    EXPECT_EQ(Json::parse(bots.out)["subtitle"], "stop at 95%");
    EXPECT_EQ(toolsOf(shell), (std::vector<std::string>{"run-slot"}));
    EXPECT_EQ(shell.started[0], (std::vector<std::string>{"/pw/workspace/tools/run-slot", "--status", "--json"}));

    // The LEAD and TASKS sections read the list only.
    shell.started.clear();
    const Json lead = Json::parse(shell.run({"fleet", "lead", "--root", "/pw"}).out);
    EXPECT_TRUE(lead["rows"].empty());
    EXPECT_EQ(lead["tone"], "violet");
    const Json open = Json::parse(shell.run({"fleet", "open-tasks", "--root", "/pw"}).out);
    EXPECT_EQ(open["rows"][0]["title"],
              (Json{{{"text", "T-1"}}, {{"text", " · check the OBS rebuild"}, {"tone", "muted"}}}));
    EXPECT_EQ(open["subtitle"], "1 open · 0 done today");
    EXPECT_TRUE(shell.started.empty());

    shell.started.clear();
    const Json topbar = Json::parse(shell.run({"fleet", "topbar", "--root", "/pw"}).out);
    EXPECT_EQ(topbar["rows"][0]["title"],
              (Json{{{"text", "slots "}, {"tone", "muted"}}, {{"text", "1/2 held"}, {"tone", "muted"}}}));
    EXPECT_EQ(topbar["rows"][1]["title"],
              (Json{{{"text", "● "}, {"tone", "done"}}, {{"text", "bot sessions up 1h 0m"}, {"tone", "muted"}}}));
    EXPECT_EQ(toolsOf(shell), (std::vector<std::string>{"run-slot", "afterglow"}));

    shell.started.clear();
    const Json needs = Json::parse(shell.run({"fleet", "needs", "--root", "/pw"}).out);
    EXPECT_TRUE(needs["rows"].empty());
    EXPECT_EQ(needs["subtitle"], "work goes on");
    // The state of the pull requests of a stopped call, and the slots for Free slot.
    EXPECT_EQ(toolsOf(shell), (std::vector<std::string>{"run-slot", "pr-wait"}));

    shell.started.clear();
    const Json panel = Json::parse(shell.run({"fleet", "panel", "--root", "/pw"}).out);
    EXPECT_EQ(panel["tabs"]["slots"]["label"], "Slots 1/2");
    EXPECT_EQ(panel["tabs"]["board"]["label"], "Board 0");
    EXPECT_EQ(toolsOf(shell), (std::vector<std::string>{"run-slot", "pr-wait", "afterglow"}));
    EXPECT_EQ(panel["bot_session_age"], "1h 0m");

    shell.started.clear();
    const Json tasks = Json::parse(shell.run({"fleet", "tasks", "--all"}).out);
    EXPECT_EQ(tasks["tasks"][0]["title"], "T-1 open · no bot · check the OBS rebuild");
    EXPECT_TRUE(Json::parse(shell.run({"fleet", "tasks", "--today"}).out)["tasks"].empty());
    // One task by its id, for a list that is long. An id that the list does not have gives no task.
    EXPECT_EQ(Json::parse(shell.run({"fleet", "tasks", "--id", "T-1"}).out)["tasks"][0]["id"], "T-1");
    EXPECT_TRUE(Json::parse(shell.run({"fleet", "tasks", "--id", "T-9"}).out)["tasks"].empty());
    EXPECT_EQ(shell.run({"fleet", "tasks", "--id", "nine"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "bots", "--id", "T-1"}).status, 2);
    const Json spawn = Json::parse(shell.run({"fleet", "spawn", "--root", "/pw"}).out);
    EXPECT_EQ(spawn["tasks"][0]["id"], "T-1");
    // A read starts no tool, and tells Agent Fleet nothing.
    EXPECT_TRUE(shell.started.empty());
}

TEST(Cli, FleetTakesItsToolsFromTheSettingOfTheList)
{
    Shell shell;
    shell.answers["run-slot"] = R"({"slots": [{"slot": 1, "state": "free"}], "waiters": []})";
    // With no folder of the repositories, the slots are unknown, and the command still prints rows.
    EXPECT_EQ(Json::parse(shell.run({"fleet", "topbar"}).out)["rows"][0]["title"],
              (Json{{{"text", "slots unknown"}, {"tone", "error"}}}));
    shell.run({"tasks", "set", "work-root", "/elsewhere"});
    shell.started.clear();
    EXPECT_EQ(Json::parse(shell.run({"fleet", "topbar"}).out)["rows"][0]["title"][1]["text"], "0/1 held");
    EXPECT_EQ(shell.started[0][0], "/elsewhere/workspace/tools/run-slot");
}

TEST(Cli, ACheckOfARelativeDirectoryIsUnderTheDirectoryOfTheCommand)
{
    // `nocti check . claude` is the check of a spawn preset: it runs in the directory of the new session.
    Shell shell;
    shell.write("pw/workspace/workspace.repos", "");
    shell.write("pw/.worktrees/fix-x/Afterglow/.claude/settings.json", "{}");
    shell.write("pw/Afterglow/.claude/settings.json", "{}");
    const auto checkIn = [&](const std::string& directory, const std::string& agent) {
        CliEnv env;
        env.cwd = shell.file(directory);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const auto status = runCli({"check", ".", agent}, in, out, err, env);
        return Outcome{status.value_or(-1), out.str(), err.str()};
    };
    EXPECT_EQ(checkIn("pw/.worktrees/fix-x/Afterglow", "claude").status, 0);
    EXPECT_EQ(checkIn("pw/.worktrees/fix-x/Afterglow", "agy").status, 1);
    const Outcome main = checkIn("pw/Afterglow", "claude");
    EXPECT_EQ(main.status, 1);
    EXPECT_NE(main.out.find("main checkout"), std::string::npos) << main.out;
}

TEST(Cli, FleetRefusesAWrongCommandLine)
{
    Shell shell;
    EXPECT_EQ(shell.run({"fleet"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "rows"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "bots", "needs"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "bots", "--today"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "bots", "--json"}).status, 2);
    EXPECT_NE(shell.run({"fleet", "rows"})
                  .err.find("lead, bots, open-tasks, topbar, needs, panel, tasks, spawn and dispatch-ready"),
              std::string::npos);
}

TEST(Cli, FleetStartsTheToolsOfTheWorkspaceAndDoesNotWaitLongForThem)
{
    // The real runner, with stub tools in a folder of the test: the path of each tool is under the root.
    const TestDir dir("cli-fleet");
    const auto tool = [&](const std::string& name, const std::string& script) {
        const std::string path = dir.file("pw/workspace/tools/" + name);
        dir.write("pw/workspace/tools/" + name, "#!/bin/sh\n" + script + "\n");
        std::filesystem::permissions(path, std::filesystem::perms::owner_all);
        return path;
    };
    const std::string runSlot = tool("run-slot",
                                     R"(echo "$*" >> "$(dirname "$0")/calls.log"
echo '{"slots": [{"slot": 1, "state": "held", "holder": "nocti", "since": 1}, {"slot": 2, "state": "free"}], "waiters": [{"holder": "phee", "since": 1}]}')");
    const std::string prWait = tool("pr-wait", "sleep 30");
    const AllowCommandsUnderTest allowed({runSlot, prWait});
    const auto run = [&](const std::vector<std::string>& args) {
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const auto status = runCli(args, in, out, err);
        return Outcome{status.value_or(-1), out.str(), err.str()};
    };
    const std::vector<std::string> options = {"--db", dir.file("tasks.db"), "--root", dir.file("pw")};
    const auto with = [&](std::vector<std::string> args) {
        args.insert(args.end(), options.begin(), options.end());
        return args;
    };
    const Outcome topbar = run(with({"fleet", "topbar"}));
    ASSERT_EQ(topbar.status, 0) << topbar.err;
    // The stub of afterglow in the sandbox fails: the row of the sessions is absent, and the slots show.
    const Json rows = Json::parse(topbar.out);
    ASSERT_EQ(rows["rows"].size(), 1U);
    EXPECT_EQ(rows["rows"][0]["title"][2]["text"], " · 1 waits");
    EXPECT_EQ(takeStubCalls(), (std::vector<std::string>{"afterglow mux ls --json"}));
    std::ifstream log(dir.file("pw/workspace/tools/calls.log"));
    std::string call;
    std::getline(log, call);
    EXPECT_EQ(call, "--status --json");

    // A tool that hangs is stopped after 2 seconds, so the command ends inside the 5 seconds of Agent Fleet.
    const auto before = std::chrono::steady_clock::now();
    const Outcome needs = run(with({"fleet", "needs"}));
    const auto took = std::chrono::steady_clock::now() - before;
    EXPECT_EQ(needs.status, 0) << needs.err;
    EXPECT_EQ(Json::parse(needs.out)["rows"].size(), 0U);
    // The tool sleeps for 30 seconds: a stop that misses it takes that long. The bound leaves room for a
    // loaded machine.
    EXPECT_LT(took, std::chrono::seconds(10));
    EXPECT_GE(took, std::chrono::milliseconds(1500));
}

TEST(Cli, HelpOfEachModePrintsItsUsage)
{
    // --help and -h print the usage of the mode on the standard output, with the exit status 0. They open no
    // task list and start no program.
    for (const std::string mode : {"tasks", "status", "fleet", "check", "config", "ask-hook", "usage", "cooldown",
                                   "mail", "systems", "preharness"})
        for (const std::string help : {"--help", "-h"}) {
            Shell shell;
            const Outcome outcome = shell.run({mode, help});
            EXPECT_EQ(outcome.status, 0) << mode << " " << help << ": " << outcome.err;
            EXPECT_TRUE(outcome.out.starts_with("usage: nocti " + mode + " "))
                << mode << " " << help << ": " << outcome.out;
            EXPECT_EQ(outcome.err, "") << mode << " " << help;
            EXPECT_TRUE(shell.started.empty()) << mode << " " << help;
            EXPECT_FALSE(std::filesystem::exists(shell.file("tasks.db"))) << mode << " " << help;
        }
    // After a verb too.
    for (const std::vector<std::string>& args : {std::vector<std::string>{"tasks", "show", "--help"},
                                                 {"tasks", "add", "-h"},
                                                 {"fleet", "bots", "--help"},
                                                 {"usage", "show", "--help"},
                                                 {"check", "dir", "claude", "-h"}}) {
        Shell shell;
        const Outcome outcome = shell.run(args);
        EXPECT_EQ(outcome.status, 0) << testing::PrintToString(args) << ": " << outcome.err;
        EXPECT_TRUE(outcome.out.starts_with("usage: nocti " + args[0] + " ")) << outcome.out;
        EXPECT_TRUE(shell.started.empty()) << testing::PrintToString(args);
        EXPECT_FALSE(std::filesystem::exists(shell.file("tasks.db"))) << testing::PrintToString(args);
    }
}

TEST(Cli, HelpInTheTextOfATaskStaysText)
{
    Shell shell;
    const Outcome added = shell.run({"tasks", "add", "explain", "--help", "and", "-h"});
    EXPECT_EQ(added.status, 0) << added.err;
    EXPECT_EQ(added.out, "T-1 open · no bot · explain --help and -h\n");
}

TEST(Cli, HelpOfTheAskHookReadsNoCall)
{
    // The hook reads its call from the standard input. With --help it prints the usage and reads nothing.
    std::istringstream in(R"({"tool_name": "Bash", "tool_input": {"command": "true"}})");
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(runCli({"ask-hook", "--help"}, in, out, err), 0);
    EXPECT_TRUE(out.str().starts_with("usage: nocti ask-hook ")) << out.str();
    EXPECT_EQ(in.peek(), '{');
}

TEST(Cli, HelpOfTheRoutePrintsItsUsage)
{
    for (const std::vector<std::string>& args : {std::vector<std::string>{"route", "--help"}, {"route", "-h"}}) {
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(runCli(args, in, out, err), 0) << testing::PrintToString(args) << ": " << err.str();
        EXPECT_TRUE(out.str().starts_with("usage: nocti route ")) << out.str();
        EXPECT_EQ(err.str(), "");
    }
}

TEST(Cli, TheCommandLineOfTheBot)
{
    const auto read = [](const std::vector<std::string>& args, BotArgs& into) {
        std::ostringstream out;
        std::ostringstream err;
        const auto status = readBotArgs(args, into, out, err);
        return std::tuple{status, out.str(), err.str()};
    };
    BotArgs bot;
    EXPECT_EQ(std::get<0>(read({"--bot", "phee", "--env", "/nowhere/phee.env", "--active"}, bot)), std::nullopt);
    EXPECT_EQ(bot.bot, "phee");
    EXPECT_EQ(bot.envPath, "/nowhere/phee.env");
    EXPECT_TRUE(bot.active);
    EXPECT_FALSE(bot.daemon);
    BotArgs none;
    EXPECT_EQ(std::get<0>(read({}, none)), std::nullopt);
    EXPECT_EQ(none.bot, "nocti");
    BotArgs router;
    EXPECT_EQ(std::get<0>(read({"--bot", "tavi", "--daemon"}, router)), std::nullopt);
    EXPECT_TRUE(router.daemon);
    // Each call sets the fields anew.
    EXPECT_EQ(std::get<0>(read({}, router)), std::nullopt);
    EXPECT_FALSE(router.daemon);
    EXPECT_EQ(router.bot, "nocti");

    // --help and -h print the usage and end the program, wherever they stand.
    for (const std::vector<std::string>& args : {std::vector<std::string>{"--help"}, {"-h"}, {"--bot", "phee", "-h"}}) {
        BotArgs into;
        const auto [status, out, err] = read(args, into);
        EXPECT_EQ(status, 0) << args.back();
        EXPECT_TRUE(out.starts_with("usage: nocti ")) << out;
        EXPECT_NE(out.find("nocti MODE --help"), std::string::npos) << out;
        EXPECT_EQ(err, "");
    }
    BotArgs version;
    EXPECT_EQ(read({"--version"}, version),
              std::tuple(std::optional<int>(0), std::string("nocti ") + Version + "\n", std::string()));

    // A wrong command line is an error, and no bot runs.
    for (const auto& [args, said] : std::vector<std::pair<std::vector<std::string>, std::string>>{
             {{"--frobnicate"}, "nocti: --frobnicate is no option"},
             {{"-x"}, "nocti: -x is no option"},
             {{"--env"}, "nocti: --env needs a value"},
             {{"--bot", "phee", "--bot"}, "nocti: --bot needs a value"},
             {{"stray"}, "nocti: \"stray\" is no mode"},
             {{"--bot", "phee", "help"}, "nocti: \"help\" is no mode"}}) {
        BotArgs into;
        const auto [status, out, err] = read(args, into);
        EXPECT_EQ(status, 2) << said;
        EXPECT_EQ(out, "");
        EXPECT_TRUE(err.starts_with(said)) << err;
    }
}

TEST(Cli, TasksWorkerUmbrellaFlagsAndDispatchReady)
{
    Shell shell;
    // Option gating: --umbrella only on add, --pane/--state only on worker.
    EXPECT_EQ(shell.run({"tasks", "list", "--umbrella", "example-org"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "add", "--pane", "5", "nope"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "worker", "T-1"}).status, 2);

    const Json added = Json::parse(shell.run({"tasks", "add", "--umbrella", "example-org", "--json", "fix login"}).out);
    EXPECT_EQ(added["umbrella"], "example-org");
    const std::string tid = added["id"];

    const Json updated =
        Json::parse(shell.run({"tasks", "worker", tid, "--pane", "19", "--state", "running", "--json"}).out);
    EXPECT_EQ(updated["worker_pane"], 19);
    EXPECT_EQ(updated["spawn_state"], "running");

    const Json dispatched = Json::parse(shell.run({"fleet", "dispatch-ready"}).out);
    EXPECT_TRUE(dispatched.contains("spawn"));
    EXPECT_TRUE(dispatched["spawn"].is_array());
}

TEST(Cli, HookLifecycleUpdatesSessionStateAndChecksOwedAnswers)
{
    Shell shell;
    const std::string stateRoot = shell.file("state");
    const std::string asterDir = stateRoot + "/aster";
    const std::string sessFile = sessionPath(asterDir);

    // --help reads no stdin and prints usage.
    {
        std::istringstream in(R"({"terminationReason":"NO_TOOL_CALL","fullyIdle":true})");
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(runCli({"--hook", "--help"}, in, out, err), 0);
        EXPECT_TRUE(out.str().starts_with("usage: nocti --hook ")) << out.str();
        EXPECT_EQ(in.peek(), '{');
    }

    // Invalid bot id returns usage error (2).
    {
        std::istringstream in("{}");
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(runCli({"--hook", "--bot", "Bad Bot", "--state", stateRoot}, in, out, err), 2);
        EXPECT_NE(err.str().find("--bot"), std::string::npos);
    }

    // Invalid JSON on stdin fails safe with {}.
    {
        std::istringstream in("not json");
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(runCli({"--hook", "--bot", "aster", "--state", stateRoot}, in, out, err), 0);
        EXPECT_EQ(out.str(), "{}\n");
    }

    // Seed an active session with one owed message and discord_next unarmed.
    SessionState state;
    state.bot = "aster";
    state.harness = "agy";
    state.active = true;
    state.lastSeq = 9;
    state.nextArmed = false;
    state.updatedAt = Now - 30;
    state.awaited = {{50, 10001, Now - 20, 9}};
    ASSERT_TRUE(writeSessionState(sessFile, state));

    const std::string idleStop =
        R"({"terminationReason":"NO_TOOL_CALL","fullyIdle":true,"continuationActive":false,"session_id":"agy-42"})";

    // Stop hook with owed answer -> continues and names the owed message + discord_next(after=9).
    Outcome res = shell.run({"--bot", "aster", "--hook", "--event", "Stop", "--state", stateRoot}, idleStop);
    EXPECT_EQ(res.status, 0) << res.err;
    Json decision = Json::parse(res.out);
    EXPECT_EQ(decision["decision"], "continue");
    EXPECT_NE(decision["reason"].get<std::string>().find("channel 50 message 10001"), std::string::npos);
    EXPECT_NE(decision["reason"].get<std::string>().find("discord_next(after=9)"), std::string::npos);
    SessionState persisted = readSessionState(sessFile);
    EXPECT_EQ(persisted.lastHookEvent, "Stop");
    EXPECT_EQ(persisted.sessionId, "agy-42");
    EXPECT_EQ(persisted.lastHookAt, Now);

    // Clear owed answers and mark discord_next armed -> Stop hook prints {}.
    persisted.awaited.clear();
    persisted.nextArmed = true;
    ASSERT_TRUE(writeSessionState(sessFile, persisted));
    res = shell.run({"--hook", "--bot", "aster", "--state", stateRoot}, idleStop);
    EXPECT_EQ(res.status, 0) << res.err;
    EXPECT_EQ(Json::parse(res.out), Json::object());

    // SessionEnd hook clears next_armed and records lifecycle event.
    res = shell.run({"--hook", "--bot", "aster", "--state", stateRoot},
                    R"({"hook_event_name":"SessionEnd","session_id":"agy-42"})");
    EXPECT_EQ(res.status, 0) << res.err;
    EXPECT_EQ(Json::parse(res.out), Json::object());
    persisted = readSessionState(sessFile);
    EXPECT_EQ(persisted.lastHookEvent, "SessionEnd");
    EXPECT_FALSE(persisted.nextArmed);

    // Without session.json, a fresh line file still allows fallback Stop reminders across repeated calls.
    const std::string legacyDir = stateRoot + "/phee";
    std::filesystem::create_directories(legacyDir);
    const std::string lineFilePath = legacyDir + "/line";
    {
        std::ofstream lineFile(lineFilePath);
        lineFile << "phee: home\n";
    }
    res = shell.run({"--hook", "--bot", "phee", "--event", "Stop", "--state", stateRoot}, idleStop);
    EXPECT_EQ(res.status, 0) << res.err;
    decision = Json::parse(res.out);
    EXPECT_EQ(decision["decision"], "continue");

    // Second Stop hook call against the legacy bot (now that session.json was written by hook 1) still continues.
    res = shell.run({"--hook", "--bot", "phee", "--event", "Stop", "--state", stateRoot}, idleStop);
    EXPECT_EQ(res.status, 0) << res.err;
    decision = Json::parse(res.out);
    EXPECT_EQ(decision["decision"], "continue");

    // Once the legacy line file becomes stale (> 600s old), Stop hook stops continuing.
    const auto staleTime = std::filesystem::file_time_type::clock::now() - std::chrono::seconds(900);
    std::filesystem::last_write_time(lineFilePath, staleTime);
    res = shell.run({"--hook", "--bot", "phee", "--event", "Stop", "--state", stateRoot}, idleStop);
    EXPECT_EQ(res.status, 0) << res.err;
    EXPECT_EQ(Json::parse(res.out), Json::object());

    // Stray positional words on --hook return exit status 2.
    {
        std::istringstream in("{}");
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(runCli({"--hook", "stray", "--state", stateRoot}, in, out, err), 2);
        EXPECT_NE(err.str().find("no words"), std::string::npos);
    }
}

TEST(Cli, TasksWorkerPaneExitedAndLeaseRelease)
{
    Shell shell;
    // Usage validation for --release and pane-exited forms.
    EXPECT_EQ(shell.run({"tasks", "list", "--release"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "worker", "--pane", "0", "--state", "exited"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "worker", "--pane", "19", "--state", "running"}).status, 2);

    const Json added = Json::parse(shell.run({"tasks", "add", "--json", "fix worker pane"}).out);
    const std::string tid = added["id"];

    // Record running worker on pane 19, then close pane 19 via --pane 19 --state exited.
    ASSERT_EQ(shell.run({"tasks", "worker", tid, "--pane", "19", "--state", "running"}).status, 0);
    shell.started.clear();
    const Outcome closed =
        shell.run({"tasks", "worker", "--pane", "19", "--state", "exited", "--reason", "worker pane closed", "--json"});
    ASSERT_EQ(closed.status, 0) << closed.err;
    const Json exitedRows = Json::parse(closed.out);
    ASSERT_EQ(exitedRows.size(), 1U);
    EXPECT_EQ(exitedRows[0]["id"], tid);
    EXPECT_EQ(exitedRows[0]["spawn_state"], "exited");
    EXPECT_EQ(exitedRows[0]["worker_pane"], 0);
    EXPECT_EQ(exitedRows[0]["reason"], "worker pane closed");
    EXPECT_FALSE(shell.started.empty()); // refreshed Agent Fleet

    // Repeated call is idempotent and does not spam Agent Fleet refresh.
    shell.started.clear();
    const Outcome repeat = shell.run({"tasks", "worker", "--pane", "19", "--state", "exited", "--json"});
    ASSERT_EQ(repeat.status, 0);
    EXPECT_EQ(Json::parse(repeat.out), Json::array());
    EXPECT_TRUE(shell.started.empty());

    // Lease a task, then release its spawning lease idempotently via --release.
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        const Task t2 = list.add({"leased task", "/tmp/d", "", "", "", {}, "cli", "", false});
        ASSERT_TRUE(list.leaseForDispatch(t2.id, "nocti", "pw", "/tmp/d", 60));
    }
    EXPECT_EQ(shell.run({"tasks", "worker", "T-2", "--bot", "nocti", "--state", "failed"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "worker", "T-2", "--release", "--pane", "5"}).status, 2);
    EXPECT_EQ(shell.run({"tasks", "worker", "T-2", "--release", "--state", "running"}).status, 2);
    // --release --bot mismatch is an idempotent no-op.
    shell.started.clear();
    const Outcome wrongBot = shell.run({"tasks", "worker", "T-2", "--release", "--bot", "aster", "--json"});
    ASSERT_EQ(wrongBot.status, 0) << wrongBot.err;
    EXPECT_EQ(Json::parse(wrongBot.out)["spawn_state"], "spawning");
    EXPECT_TRUE(shell.started.empty());

    // Default --release (omitting --state) releases matching bot to pending and clears dispatch-assigned bot.
    const Outcome releasedDefault = shell.run({"tasks", "worker", "T-2", "--release", "--bot", "nocti", "--json"});
    ASSERT_EQ(releasedDefault.status, 0) << releasedDefault.err;
    EXPECT_EQ(Json::parse(releasedDefault.out)["spawn_state"], "pending");
    EXPECT_EQ(Json::parse(releasedDefault.out)["bot"], "");

    // Re-lease and test explicit --state failed.
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        ASSERT_TRUE(list.leaseForDispatch(2, "nocti", "pw", "/tmp/d", 60));
    }
    const Outcome released = shell.run({"tasks", "worker", "T-2", "--release", "--bot", "nocti", "--state", "failed",
                                        "--reason", "spawn failed", "--json"});
    ASSERT_EQ(released.status, 0) << released.err;
    const Json relJson = Json::parse(released.out);
    EXPECT_EQ(relJson["spawn_state"], "failed");
    EXPECT_EQ(relJson["reason"], "spawn failed");

    // Second --release is a no-op (no refresh).
    shell.started.clear();
    const Outcome relRepeat = shell.run({"tasks", "worker", "T-2", "--release", "--state", "pending", "--json"});
    ASSERT_EQ(relRepeat.status, 0);
    EXPECT_EQ(Json::parse(relRepeat.out)["spawn_state"], "failed");
    EXPECT_TRUE(shell.started.empty());
}

TEST(Cli, FleetDispatchReadyReconcilesLivePanesAndSessions)
{
    Shell shell;
    // Flag gating and validation.
    EXPECT_EQ(shell.run({"fleet", "panel", "--live-panes", "1,2"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "dispatch-ready", "--live-panes", "abc"}).status, 2);
    EXPECT_EQ(shell.run({"fleet", "dispatch-ready", "--live-panes", "0"}).status, 2);

    shell.write("root/.claude/settings.json", "{}");
    shell.write("root/example-org/.nocti-umbrella.json", R"({"name":"example-org","work_policy":"git-repo"})");
    shell.dir("root/example-org/app/.git");
    const std::string appDir = shell.file("root/example-org/app");

    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.setSetting("max-workers", "1");
        list.registerBot({"nocti", "claude-1", "claude", "worker", "", shell.dir("state/nocti"), 0, {}, 0, {}});
        const Task t1 = list.add({"dead worker", appDir, "", "", "", {}, "cli", "", false});
        list.recordWorker(t1.id, 19, "", "running");
        list.add({"queued task", appDir, "", "", "", {}, "cli", "", false});
    }

    // Advance past 30s grace window.
    shell.clock += 35;

    // Supply whitespace-padded --live-panes and --live-sessions: afterglow must NOT be called!
    shell.started.clear();
    const Outcome byFlags =
        shell.run({"fleet", "dispatch-ready", "--live-panes", " \t 1 , 2 \t ", "--live-sessions", " \t "});
    ASSERT_EQ(byFlags.status, 0) << byFlags.err;
    for (const auto& cmd : shell.started)
        EXPECT_NE(cmd.front(), "afterglow");
    const Json resp = Json::parse(byFlags.out);
    ASSERT_EQ(resp["reconciled"].size(), 1U) << resp.dump(2);
    EXPECT_EQ(resp["reconciled"][0], "T-1");
    ASSERT_EQ(resp["spawn"].size(), 1U) << resp.dump(2);
    EXPECT_EQ(resp["spawn"][0]["task"], "T-2");

    // Malformed afterglow ctl ls JSON array must NOT mark panesKnown=true or reap active pane worker.
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.recordWorker(2, 22, "", "running");
        list.add({"third task", appDir, "", "", "", {}, "cli", "", false});
    }
    shell.clock += 35;
    shell.customRun = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv.size() >= 3 && argv[0] == "afterglow" && argv[1] == "ctl" && argv[2] == "ls")
            return R"([{"id": "not-a-number"}])";
        if (argv.size() >= 3 && argv[0] == "afterglow" && argv[1] == "mux" && argv[2] == "ls")
            return R"([])";
        return std::nullopt;
    };
    const Outcome malformed = shell.run({"fleet", "dispatch-ready"});
    ASSERT_EQ(malformed.status, 0) << malformed.err;
    const Json malformedJson = Json::parse(malformed.out);
    EXPECT_TRUE(malformedJson["reconciled"].empty()) << malformedJson.dump(2);
    EXPECT_TRUE(malformedJson["spawn"].empty()) << malformedJson.dump(2);

    // Verify automatic afterglow ctl ls / mux ls querying when live flags are omitted and JSON is valid.
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.recordWorker(2, 0, "worker-T-2", "running");
    }
    shell.clock += 35;
    shell.customRun = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv.size() >= 3 && argv[0] == "afterglow" && argv[1] == "ctl" && argv[2] == "ls")
            return R"([{"id": 5}])";
        if (argv.size() >= 3 && argv[0] == "afterglow" && argv[1] == "mux" && argv[2] == "ls")
            return R"([{"name": "other-session"}])";
        return std::nullopt;
    };
    const Outcome byRunner = shell.run({"fleet", "dispatch-ready"});
    ASSERT_EQ(byRunner.status, 0) << byRunner.err;
    const Json resp2 = Json::parse(byRunner.out);
    ASSERT_EQ(resp2["reconciled"].size(), 1U) << resp2.dump(2);
    EXPECT_EQ(resp2["reconciled"][0], "T-2");
    ASSERT_EQ(resp2["spawn"].size(), 1U) << resp2.dump(2);
    EXPECT_EQ(resp2["spawn"][0]["task"], "T-3");
}

TEST(Cli, FleetPanelAndBotsExposeLivenessFromLockAndSessionJson)
{
    Shell shell;
    const std::string asterDir = shell.dir("state/aster");
    const std::string pheeDir = shell.dir("state/phee");
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.registerBot({"aster", "agy-1", "agy", "worker", "", asterDir, 0, {}, 0, {}});
        list.registerBot({"phee", "claude-2", "claude", "worker", "", pheeDir, 0, {}, 0, {}});
    }
    SessionState asterSess;
    asterSess.bot = "aster";
    asterSess.active = true;
    asterSess.nextArmed = true;
    asterSess.updatedAt = shell.clock - 10;
    ASSERT_TRUE(writeSessionState(sessionPath(asterDir), asterSess));

    shell.locked = [&](const std::string& lock) {
        return lock == asterDir + "/aster.lock";
    };

    const Outcome panelOut = shell.run({"fleet", "panel"});
    ASSERT_EQ(panelOut.status, 0) << panelOut.err;
    const Json panel = Json::parse(panelOut.out);
    ASSERT_EQ(panel["bots"].size(), 2U);
    EXPECT_EQ(panel["bots"][0]["bot"], "aster");
    EXPECT_EQ(panel["bots"][0]["liveness"], "quiet");
    EXPECT_FALSE(panel["bots"][0]["ended"]);
    EXPECT_EQ(panel["bots"][1]["bot"], "phee");
    EXPECT_EQ(panel["bots"][1]["liveness"], "gone");
    EXPECT_TRUE(panel["bots"][1]["ended"]);

    const Outcome botsOut = shell.run({"fleet", "bots"});
    ASSERT_EQ(botsOut.status, 0) << botsOut.err;
    const Json bots = Json::parse(botsOut.out);
    ASSERT_EQ(bots["rows"].size(), 2U);
    EXPECT_EQ(bots["rows"][0]["liveness"], "quiet");
    EXPECT_FALSE(bots["rows"][0]["ended"]);
    EXPECT_EQ(bots["rows"][1]["liveness"], "gone");
    EXPECT_TRUE(bots["rows"][1]["ended"]);
}

TEST(Cli, MailSendReadPeersRegisterAndHelp)
{
    Shell shell;
    const std::string ipc = shell.file("ipc");

    const Outcome help = shell.run({"mail", "--help"});
    EXPECT_EQ(help.status, 0);
    EXPECT_TRUE(help.out.starts_with("usage: nocti mail "));

    const Outcome sent = shell.run({"mail", "send", "--ipc-dir", ipc, "--from", "aster", "--to", "phee", "--kind",
                                    "handoff", "--task", "T-7", "--json", "--", "check", "--flag", "text"});
    ASSERT_EQ(sent.status, 0) << sent.err;
    const Json sentJson = Json::parse(sent.out);
    EXPECT_EQ(sentJson["seq"], 1);
    EXPECT_EQ(sentJson["from"], "aster");
    EXPECT_EQ(sentJson["to"], "phee");
    EXPECT_EQ(sentJson["kind"], "handoff");
    EXPECT_EQ(sentJson["task"], 7);
    EXPECT_EQ(sentJson["body"], "check --flag text");

    const Outcome sent2 =
        shell.run({"mail", "send", "--ipc-dir", ipc, "--from", "nocti", "--to", "phee", "second message"});
    ASSERT_EQ(sent2.status, 0) << sent2.err;
    EXPECT_NE(sent2.out.find("#2 nocti -> phee [note]: second message"), std::string::npos);

    const Outcome readUnread =
        shell.run({"mail", "read", "--ipc-dir", ipc, "--bot", "phee", "--unread", "--ack", "1", "--json"});
    ASSERT_EQ(readUnread.status, 0) << readUnread.err;
    const Json unreadJson = Json::parse(readUnread.out);
    EXPECT_EQ(unreadJson["ack_seq"], 1);
    EXPECT_EQ(unreadJson["last_seq"], 2);
    ASSERT_EQ(unreadJson["messages"].size(), 1U);
    EXPECT_EQ(unreadJson["messages"][0]["seq"], 2);

    EXPECT_EQ(shell.run({"mail", "read", "--ipc-dir", ipc, "--bot", "phee", "--after", "1", "--unread"}).status, 2);

    // --ack 0 does not create an ack file for a fresh mailbox.
    const Outcome ackZero = shell.run({"mail", "read", "--ipc-dir", ipc, "--bot", "vesper", "--ack", "0", "--json"});
    ASSERT_EQ(ackZero.status, 0) << ackZero.err;
    EXPECT_FALSE(std::filesystem::exists(ipc + "/vesper.ack"));

    // Per-verb invalid options, empty --ipc-dir, and bogus verbs fail with exit status 2.
    EXPECT_EQ(shell.run({"mail", "bogus"}).status, 2);
    EXPECT_EQ(shell.run({"mail", "send", "--ipc-dir", "", "--from", "aster", "--to", "phee", "hi"}).status, 2);
    EXPECT_EQ(shell.run({"mail", "send", "--ipc-dir", ipc, "--from", "aster", "--to", "phee", "--unread", "hi"}).status,
              2);
    EXPECT_EQ(shell.run({"mail", "peers", "--ipc-dir", ipc, "--bot", "aster"}).status, 2);
    EXPECT_EQ(shell.run({"mail", "register", "--ipc-dir", ipc, "--bot", "aster", "--pid", "9999999999999"}).status, 2);

    const Outcome reg = shell.run(
        {"mail", "register", "--ipc-dir", ipc, "--bot", "aster", "--task", "T-7", "--cwd", "/work/a", "--json"});
    ASSERT_EQ(reg.status, 0) << reg.err;
    const Json regJson = Json::parse(reg.out);
    EXPECT_EQ(regJson["bot"], "aster");
    EXPECT_EQ(regJson["task"], 7);
    EXPECT_EQ(regJson["cwd"], "/work/a");

    const Outcome peersOut = shell.run({"mail", "peers", "--ipc-dir", ipc, "--json"});
    ASSERT_EQ(peersOut.status, 0) << peersOut.err;
    const Json peers = Json::parse(peersOut.out);
    ASSERT_EQ(peers.size(), 1U);
    EXPECT_EQ(peers[0]["bot"], "aster");
}

TEST(Cli, SystemsAddListStatusRemoveAndHelp)
{
    Shell shell;
    const Outcome help = shell.run({"systems", "--help"});
    EXPECT_EQ(help.status, 0);
    EXPECT_TRUE(help.out.starts_with("usage: nocti systems "));

    EXPECT_EQ(shell.run({"systems"}).out, "no systems\n");

    const Outcome added = shell.run({"systems", "add",    "gpu-1",  "--host",   "gpu1.lan", "--kind", "gpu-builder",
                                     "--arch",  "x86_64", "--gpu",  "RTX 4090", "--slots",  "4",      "--tag",
                                     "cuda",    "--tag",  "nix,ci", "--notes",  "primary",  "--json"});
    ASSERT_EQ(added.status, 0) << added.err;
    const Json addedJson = Json::parse(added.out);
    EXPECT_EQ(addedJson["name"], "gpu-1");
    EXPECT_EQ(addedJson["kind"], "gpu-builder");
    EXPECT_EQ(addedJson["slots"], 4);
    EXPECT_EQ(addedJson["tags"], (Json{"cuda", "nix", "ci"}));

    ASSERT_EQ(
        shell.run({"systems", "add", "pi-1", "--host", "pi1.lan", "--kind", "arm64", "--tags", "edge,lowpower"}).status,
        0);

    const Outcome filtered = shell.run({"systems", "list", "--kind", "arm64", "--json"});
    ASSERT_EQ(filtered.status, 0) << filtered.err;
    const Json listJson = Json::parse(filtered.out);
    ASSERT_EQ(listJson.size(), 1U);
    EXPECT_EQ(listJson[0]["name"], "pi-1");
    EXPECT_EQ(listJson[0]["tags"], (Json{"edge", "lowpower"}));

    const Outcome busy = shell.run({"systems", "status", "gpu-1", "busy", "--notes", "building", "--json"});
    ASSERT_EQ(busy.status, 0) << busy.err;
    const Json busyJson = Json::parse(busy.out);
    EXPECT_EQ(busyJson["status"], "busy");
    EXPECT_EQ(busyJson["notes"], "building");

    const Outcome removed = shell.run({"systems", "remove", "pi-1", "--json"});
    ASSERT_EQ(removed.status, 0) << removed.err;
    EXPECT_TRUE(Json::parse(removed.out)["removed"].get<bool>());

    // Usage errors fail before opening/creating the DB and reject disallowed per-verb options or empty --status.
    EXPECT_EQ(shell.run({"systems", "add", "bad"}).status, 2);
    EXPECT_EQ(shell.run({"systems", "add", "ok", "--host", "h", "--kind", "server", "--status", ""}).status, 2);
    EXPECT_EQ(shell.run({"systems", "list", "--host", "h"}).status, 2);
    EXPECT_EQ(shell.run({"systems", "remove", "gpu-1", "--kind", "server"}).status, 2);

    Shell fresh;
    EXPECT_EQ(fresh.run({"systems", "bogus"}).status, 2);
    EXPECT_FALSE(std::filesystem::exists(fresh.file("tasks.db")));
}

TEST(Cli, PreharnessTestValidatesBuiltInsFilesAndUsageErrors)
{
    Shell shell;
    const Outcome help = shell.run({"preharness", "--help"});
    EXPECT_EQ(help.status, 0);
    EXPECT_TRUE(help.out.starts_with("usage: nocti preharness "));

    // Built-in rules pass in text and JSON modes.
    const Outcome builtInText = shell.run({"preharness", "test"});
    EXPECT_EQ(builtInText.status, 0) << builtInText.err;
    EXPECT_NE(builtInText.out.find("ok: 4 rules"), std::string::npos) << builtInText.out;

    const Outcome builtInJson = shell.run({"preharness", "test", "--json"});
    EXPECT_EQ(builtInJson.status, 0) << builtInJson.err;
    const Json builtInDoc = Json::parse(builtInJson.out);
    EXPECT_TRUE(builtInDoc["ok"].get<bool>());
    EXPECT_EQ(builtInDoc["rules"], 4);
    EXPECT_GE(builtInDoc["cases"].get<int>(), 24);
    EXPECT_TRUE(builtInDoc["errors"].empty());

    // Valid custom rule file passes.
    const std::string distFile = std::string(NOCTI_DIST_DIR) + "/preharness-rules.json";
    const Outcome distOut = shell.run({"preharness", "test", distFile, "--json"});
    EXPECT_EQ(distOut.status, 0) << distOut.err;
    EXPECT_TRUE(Json::parse(distOut.out)["ok"].get<bool>());

    // Failing rule file returns exit status 1 with errors.
    shell.write("failing.json", R"({
        "version": 1,
        "rules": [{
            "name": "bad",
            "action": "caution",
            "why": "test failure",
            "pattern": "needle",
            "tests": {"should_match": ["haystack"], "should_not_match": ["other"]}
        }]
    })");
    const Outcome failText = shell.run({"preharness", "test", shell.file("failing.json")});
    EXPECT_EQ(failText.status, 1);
    EXPECT_NE(failText.out.find("failed:"), std::string::npos) << failText.out;
    EXPECT_NE(failText.out.find("should_match"), std::string::npos) << failText.out;

    const Outcome failJson = shell.run({"preharness", "test", shell.file("failing.json"), "--json"});
    EXPECT_EQ(failJson.status, 1);
    const Json failDoc = Json::parse(failJson.out);
    EXPECT_FALSE(failDoc["ok"].get<bool>());
    EXPECT_FALSE(failDoc["errors"].empty());

    // Missing file returns exit status 1 in text and JSON modes.
    const Outcome missText = shell.run({"preharness", "test", shell.file("missing.json")});
    EXPECT_EQ(missText.status, 1);
    EXPECT_NE(missText.out.find("no such file"), std::string::npos) << missText.out;

    const Outcome missJson = shell.run({"preharness", "test", shell.file("missing.json"), "--json"});
    EXPECT_EQ(missJson.status, 1);
    const Json missDoc = Json::parse(missJson.out);
    EXPECT_FALSE(missDoc["ok"].get<bool>());
    EXPECT_FALSE(missDoc["errors"].empty());

    // Usage errors return exit status 2 before any file I/O.
    EXPECT_EQ(shell.run({"preharness"}).status, 2);
    EXPECT_EQ(shell.run({"preharness", "bogus"}).status, 2);
    EXPECT_EQ(shell.run({"preharness", "test", "--bad-flag"}).status, 2);
    EXPECT_EQ(shell.run({"preharness", "test", ""}).status, 2);
    EXPECT_EQ(shell.run({"preharness", "test", "a.json", "b.json"}).status, 2);
}

TEST(Cli, UsageShowPrintsSlowPacingLineAndHonorsCooldown)
{
    Shell shell;
    const std::string line =
        Json{{"context_window", {{"used_percentage", 70}}},
             {"rate_limits", {{"five_hour", {{"used_percentage", 30}, {"resets_at", Now + 3600}}}}}}
            .dump();
    ASSERT_EQ(shell.run({"usage", "record", "--bot", "aster"}, line).status, 0);
    // usage show does not create a missing task list DB.
    EXPECT_FALSE(std::filesystem::exists(shell.file("tasks.db")));
    const Outcome text = shell.run({"usage", "show", "--bot", "aster"});
    EXPECT_EQ(text.status, 0);
    EXPECT_FALSE(std::filesystem::exists(shell.file("tasks.db")));
    EXPECT_NE(text.out.find("pacing: slow (max 1 subagent): context at 70%\n"), std::string::npos) << text.out;
    const Outcome jsonOut = shell.run({"usage", "show", "--bot", "aster", "--json"});
    EXPECT_EQ(jsonOut.status, 0);
    const Json parsed = Json::parse(jsonOut.out);
    EXPECT_EQ(parsed["pacing"]["level"], "slow");
    EXPECT_EQ(parsed["pacing"]["max_subagents"], 1);

    // When an active cooldown exists in the task list DB, usage show reports pause pacing.
    {
        TaskList list(shell.file("tasks.db"), [&shell] {
            return shell.clock;
        });
        list.registerBot({"aster", "agy-1", "agy", "worker", "", shell.dir("state/aster"), 0, {}, 0, {}});
        list.setCooldown("aster", shell.clock + 1800, "a rate limit");
    }
    const Outcome cdText = shell.run({"usage", "show", "--bot", "aster"});
    EXPECT_EQ(cdText.status, 0);
    EXPECT_NE(cdText.out.find("pacing: pause (max 0 subagents): cooldown active\n"), std::string::npos) << cdText.out;
    const Outcome cdJson = shell.run({"usage", "show", "--bot", "aster", "--json"});
    EXPECT_EQ(cdJson.status, 0);
    EXPECT_EQ(Json::parse(cdJson.out)["pacing"]["level"], "pause");
    EXPECT_EQ(Json::parse(cdJson.out)["pacing"]["max_subagents"], 0);
}
