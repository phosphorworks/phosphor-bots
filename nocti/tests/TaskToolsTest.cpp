// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TaskTools.h"

#include "TestDir.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <sstream>

using namespace Nocti;
using Bots::McpServer;
using Bots::ToolError;
using Json = nlohmann::json;

namespace {

/// A folder of repositories, one task list, and the tools of two bots on it.
struct World : TestDir
{
    std::shared_ptr<TaskList> list;
    std::mutex mutex;
    std::vector<std::vector<std::string>> fleetCalls;
    Fleet fleet{true, "", [this](const std::vector<std::string>& argv) -> std::optional<std::string> {
                    const std::lock_guard lock(mutex);
                    fleetCalls.push_back(argv);
                    return std::nullopt;
                }};
    std::string refusal;
    int started = 0;
    std::string agent = "claude";
    std::string worktree;
    std::string mainCheckout;
    TaskTools nocti;
    TaskTools phee;

    World()
        : TestDir("tasktools")
        , list(std::make_shared<TaskList>(file("tasks.db")))
        , nocti(optionsOf("nocti", "claude-1"), opener(), &fleet)
        , phee(optionsOf("phee", "claude-2"), opener(), &fleet)
    {
        write("pw/workspace/workspace.repos", "");
        write("pw/workspace/.claude/settings.json", "{}");
        write("pw/.worktrees/fix-x/Afterglow/.claude/settings.json", "{}");
        write("pw/Afterglow/.claude/settings.json", "{}");
        worktree = (path / "pw/.worktrees/fix-x/Afterglow").string();
        mainCheckout = (path / "pw/Afterglow").string();
    }
    std::function<std::shared_ptr<TaskList>()> opener()
    {
        return [this] {
            return list;
        };
    }
    TaskTools::Options optionsOf(const std::string& bot, const std::string& account)
    {
        return {bot,
                account,
                [this] {
                    return agent;
                },
                {},
                [this] {
                    return refusal;
                },
                [this] {
                    ++started;
                }};
    }
    std::size_t refreshes()
    {
        fleet.join();
        const std::lock_guard lock(mutex);
        return fleetCalls.size();
    }
};

std::string failure(const std::function<void()>& run)
{
    try {
        run();
    } catch (const std::exception& error) {
        return error.what();
    }
    return {};
}

} // namespace

TEST(TaskTools, OpenMakesAndClaimsATask)
{
    World world;
    const Json answer = world.nocti.open({{"request", "check the rebuild"},
                                          {"directory", world.worktree},
                                          {"origin", "50/123"},
                                          {"prs", {"packaging#70"}}});
    EXPECT_EQ(answer["task"], "T-1");
    EXPECT_EQ(answer["state"], "claimed");
    EXPECT_EQ(answer["bot"], "nocti");
    EXPECT_EQ(answer["prs"], Json::array({"packaging#70"}));
    const Task task = *world.list->get(1);
    EXPECT_EQ(task.account, "claude-1");
    EXPECT_EQ(task.routeStep, "direct");
    EXPECT_EQ(task.source, "nocti");
    EXPECT_EQ(task.origin, "50/123");
    EXPECT_GE(world.refreshes(), 2U); // the open and the claim
    EXPECT_NE(failure([&] {
                  world.nocti.open({{"directory", world.worktree}});
              }).find("request is needed"),
              std::string::npos);
}

TEST(TaskTools, ATaskOnTheMainCheckoutStaysOpenWithItsReason)
{
    World world;
    const std::string said = failure([&] {
        world.nocti.open({{"request", "fix the tab bar"}, {"directory", world.mainCheckout}});
    });
    EXPECT_NE(said.find("T-1 stays open"), std::string::npos) << said;
    EXPECT_NE(said.find("the main checkout of Afterglow"), std::string::npos) << said;
    // The error says how to go on with the same task, so that no second task is opened for it.
    EXPECT_NE(said.find("call task_claim with task T-1"), std::string::npos) << said;
    Task task = *world.list->get(1);
    EXPECT_EQ(task.state, "open");
    EXPECT_EQ(task.bot, "nocti");
    EXPECT_NE(task.reason.find("the main checkout of Afterglow"), std::string::npos);
    // With the worktree of its change set, the same bot claims it, and the reason goes.
    const Json answer = world.nocti.claim({{"task", "T-1"}, {"directory", world.worktree}});
    EXPECT_EQ(answer["state"], "claimed");
    task = *world.list->get(1);
    EXPECT_EQ(task.reason, "");
    EXPECT_EQ(task.directory, world.worktree);
}

TEST(TaskTools, AWrongArgumentOfOpenLeavesNoTask)
{
    World world;
    EXPECT_NE(failure([&] {
                  world.nocti.open({{"request", "a task"}, {"directory", world.worktree}, {"prs", "Afterglow#1"}});
              }).find("prs is not a list"),
              std::string::npos);
    EXPECT_NE(failure([&] {
                  world.nocti.open({{"request", 7}, {"directory", world.worktree}});
              }).find("request is not a text"),
              std::string::npos);
    EXPECT_TRUE(world.list->list("all").empty());
}

TEST(TaskTools, TheRootOfTheListDecidesWhereNoOptionDoes)
{
    World world;
    // The workspace worktree of the set has the manifest too: the check still knows the worktree beside it.
    world.write("pw/.worktrees/fix-x/workspace/workspace.repos", "");
    EXPECT_EQ(world.nocti.open({{"request", "a task"}, {"directory", world.worktree}})["state"], "claimed");
    // With another root in the settings of the list, the same directory is outside.
    world.list->setSetting("work-root", world.dir("other"));
    EXPECT_NE(failure([&] {
                  world.nocti.open({{"request", "a second task"}, {"directory", world.worktree}});
              }).find("outside the phosphor-works folder"),
              std::string::npos);
}

TEST(TaskTools, TheCheckAsksForTheSetupOfTheAgent)
{
    World world;
    world.list->add({"a big task", world.worktree, "", "", "", {}, "cli", "", false});
    world.agent = "agy"; // the worktree has no .agents folder
    EXPECT_NE(failure([&] {
                  world.nocti.claim({{"task", "T-1"}});
              }).find("no .agents setup"),
              std::string::npos);
    EXPECT_EQ(world.list->get(1)->reason, "no .agents setup");
    world.agent = "claude";
    EXPECT_EQ(world.nocti.claim({{"task", "1"}})["state"], "claimed");
}

TEST(TaskTools, OneBotWinsAClaim)
{
    World world;
    world.list->add({"a task", world.worktree, "", "", "", {}, "cli", "", false});
    EXPECT_EQ(world.phee.claim({{"task", "T-1"}})["bot"], "phee");
    EXPECT_NE(failure([&] {
                  world.nocti.claim({{"task", "T-1"}});
              }).find("phee has T-1"),
              std::string::npos);
    // A repeat by the winner changes nothing and says the same.
    const auto before = world.refreshes();
    EXPECT_EQ(world.phee.claim({{"task", "T-1"}})["state"], "claimed");
    EXPECT_EQ(world.refreshes(), before);
    EXPECT_NE(failure([&] {
                  world.nocti.claim({{"task", "T-9"}});
              }).find("not in the task list"),
              std::string::npos);
    EXPECT_NE(failure([&] {
                  world.nocti.claim({{"task", "soon"}});
              }).find("the id of a task"),
              std::string::npos);
}

TEST(TaskTools, AClaimSetsTheHeaderFieldsOfThePaneAndTheEndTakesThemAway)
{
    World world;
    std::mutex mutex;
    std::vector<std::vector<std::string>> calls;
    // A bot in a pane, with the refresh off: every call is one of the pane variables.
    Fleet inPane(false, "7", [&](const std::vector<std::string>& argv) -> std::optional<std::string> {
        const std::lock_guard lock(mutex);
        calls.push_back(argv);
        return std::nullopt;
    });
    TaskTools tools(world.optionsOf("nocti", "claude-1"), world.opener(), &inPane);
    world.list->add({"check the rebuild", world.worktree, "", "small", "model", 0.93, "tavi", "", false});
    tools.claim({{"task", "T-1"}});
    inPane.join();
    ASSERT_EQ(calls.size(), 1U);
    EXPECT_EQ(calls[0],
              (std::vector<std::string>{"afterglow", "ctl", "set-user-var", "agent_x_account=claude-1",
                                        "agent_x_route=small by model", "agent_x_task=T-1"}));
    // A claim that fails sets nothing.
    TaskTools other(world.optionsOf("phee", "claude-2"), world.opener(), &inPane);
    EXPECT_FALSE(failure([&] {
                     other.claim({{"task", "T-1"}});
                 }).empty());
    inPane.join();
    EXPECT_EQ(calls.size(), 1U);
    tools.finish({{"task", "T-1"}});
    inPane.join();
    ASSERT_EQ(calls.size(), 2U);
    EXPECT_EQ(calls[1],
              (std::vector<std::string>{"afterglow", "ctl", "set-user-var", "agent_x_account=claude-1",
                                        "agent_x_route=", "agent_x_task="}));
    // A direct request has no size: the field names what decided.
    tools.open({{"request", "fix the tab bar"}, {"directory", world.worktree}});
    inPane.join();
    ASSERT_EQ(calls.size(), 3U);
    EXPECT_EQ(calls[2][4], "agent_x_route=direct");
    EXPECT_EQ(calls[2][5], "agent_x_task=T-2");
    // The header shows the task that the bot has, not the task of the last call: with two tasks, the end of
    // the second one leaves the first one in the header.
    tools.open({{"request", "a second request"}, {"directory", world.worktree}});
    tools.finish({{"task", "T-3"}});
    inPane.join();
    EXPECT_EQ(calls.back()[5], "agent_x_task=T-2");
    // A session that starts with a task shows it.
    calls.clear();
    tools.showTask();
    inPane.join();
    ASSERT_EQ(calls.size(), 1U);
    EXPECT_EQ(calls[0][5], "agent_x_task=T-2");
}

TEST(TaskTools, UpdateFinishAndReport)
{
    World world;
    world.nocti.open({{"request", "a task"}, {"directory", world.worktree}});
    Json answer = world.nocti.update(
        {{"task", "T-1"}, {"state", "working"}, {"progress", "2 of 4"}, {"prs", {"Afterglow#300", "Afterglow#300"}}});
    EXPECT_EQ(answer["state"], "working");
    EXPECT_EQ(answer["progress"], "2 of 4");
    EXPECT_EQ(answer["prs"], Json::array({"Afterglow#300"}));
    EXPECT_NE(failure([&] {
                  world.phee.update({{"task", "T-1"}, {"state", "review"}});
              }).find("phee does not have T-1"),
              std::string::npos);
    EXPECT_NE(failure([&] {
                  world.nocti.update({{"task", "T-1"}, {"directory", world.mainCheckout}});
              }).find("does not pass the check"),
              std::string::npos);
    EXPECT_NE(failure([&] {
                  world.nocti.update({{"task", "T-1"}, {"prs", "Afterglow#300"}});
              }).find("prs is not a list"),
              std::string::npos);
    EXPECT_EQ(world.nocti.report({{"task", "T-1"}, {"text", "Done. The tests pass."}})["report"], "kept");
    EXPECT_EQ(world.list->report(1)->text, "Done. The tests pass.");
    EXPECT_NE(failure([&] {
                  world.phee.report({{"task", "T-1"}, {"text", "x"}});
              }).find("does not have"),
              std::string::npos);
    EXPECT_NE(failure([&] {
                  world.nocti.report({{"task", "T-1"}, {"text", std::string(16001, 'x')}});
              }).find("longer than"),
              std::string::npos);
    answer = world.nocti.finish({{"task", "T-1"}});
    EXPECT_EQ(answer["state"], "done");
    EXPECT_EQ(world.nocti.finish({{"task", "T-1"}, {"result", "done"}})["state"], "done");
    world.nocti.open({{"request", "another"}, {"directory", world.worktree}});
    answer = world.nocti.finish({{"task", "T-2"}, {"result", "failed"}, {"reason", "the API is gone"}});
    EXPECT_EQ(answer["state"], "failed");
    EXPECT_EQ(answer["reason"], "the API is gone");
}

TEST(TaskTools, TheToolsAreTheSameForBothClientsAndRefuseAPassiveSession)
{
    for (const char* client : {"claude-code", "antigravity-client"}) {
        World world;
        std::istringstream in;
        std::ostringstream out;
        McpServer mcp({"nocti", "1", "", false, {"claude-code", "antigravity-client"}}, in, out);
        world.nocti.registerTools(mcp);
        for (const char* tool : {"task_open", "task_claim", "task_update", "task_finish", "task_report"})
            EXPECT_TRUE(mcp.tools().contains(tool)) << tool;
        mcp.handleLine(Json{{"jsonrpc", "2.0"},
                            {"id", 1},
                            {"method", "initialize"},
                            {"params", {{"protocolVersion", "2025-06-18"}, {"clientInfo", {{"name", client}}}}}}
                           .dump());
        const auto call = [&](int id, const Json& arguments) {
            out.str("");
            mcp.handleLine(Json{{"jsonrpc", "2.0"},
                                {"id", id},
                                {"method", "tools/call"},
                                {"params", {{"name", "task_open"}, {"arguments", arguments}}}}
                               .dump());
            mcp.joinCalls();
            return Json::parse(out.str())["result"];
        };
        Json result = call(2, {{"request", "a task"}, {"directory", world.worktree}});
        EXPECT_FALSE(result.value("isError", false)) << result.dump();
        EXPECT_NE(result["content"][0]["text"].get<std::string>().find("T-1"), std::string::npos);
        // A session that does not drive the bot gets the bot's refusal, and the list does not change.
        EXPECT_EQ(world.started, 1);
        world.refusal = "Another session holds Nocti.";
        result = call(3, {{"request", "another"}, {"directory", world.worktree}});
        EXPECT_TRUE(result.value("isError", false));
        EXPECT_NE(result["content"][0]["text"].get<std::string>().find("Another session holds"), std::string::npos);
        EXPECT_EQ(world.list->list("all").size(), 1U);
        // A refusal of the list is the tool's error, not a failure of the server.
        world.refusal.clear();
        out.str("");
        mcp.handleLine(Json{{"jsonrpc", "2.0"},
                            {"id", 4},
                            {"method", "tools/call"},
                            {"params", {{"name", "task_finish"}, {"arguments", {{"task", "T-7"}}}}}}
                           .dump());
        mcp.joinCalls();
        result = Json::parse(out.str())["result"];
        EXPECT_TRUE(result.value("isError", false));
        EXPECT_NE(result["content"][0]["text"].get<std::string>().find("T-7 is not in the task list"),
                  std::string::npos);
    }
}

TEST(TaskTools, EachCallThatIsNotRefusedIsReported)
{
    World world;
    int calls = 0;
    TaskTools::Options options = world.optionsOf("nocti", "claude-1");
    options.called = [&calls] {
        ++calls;
    };
    TaskTools tools(options, world.opener(), nullptr);
    std::istringstream in;
    std::ostringstream out;
    McpServer mcp({"nocti", "1", "", false, {}}, in, out);
    tools.registerTools(mcp);
    const auto claim = [&] {
        return failure([&] {
            mcp.tools().at("task_claim").call({{"task", "T-9"}});
        });
    };
    // A call that fails came from a model that answers too. A refused one can be of another account.
    EXPECT_NE(claim(), "");
    EXPECT_NE(claim(), "");
    EXPECT_EQ(calls, 2);
    world.refusal = "Another session holds Nocti.";
    EXPECT_EQ(claim(), "Another session holds Nocti.");
    EXPECT_EQ(calls, 2);
}

TEST(TaskTools, AListThatCannotOpenIsTheToolsError)
{
    const TestDir dir("tasktools");
    dir.write("file", "x");
    TaskTools tools({"nocti", "", {}, {}, {}, {}}, lazyTaskList(dir.file("file/under/tasks.db")), nullptr);
    std::istringstream in;
    std::ostringstream out;
    McpServer mcp({"nocti", "1", "", false, {}}, in, out);
    tools.registerTools(mcp);
    EXPECT_NE(failure([&] {
                  mcp.tools().at("task_claim").call({{"task", "T-1"}});
              }).find("the task list"),
              std::string::npos);
}

TEST(TaskTools, AskKeepsTheQuestionAndReturnsAtOnce)
{
    World world;
    world.nocti.open({{"request", "fix the tab bar"}, {"directory", world.worktree}});
    const std::size_t before = world.refreshes();
    const Json answer = world.nocti.ask({{"task", "T-1"}, {"question", "Which base?"}, {"options", {"main", "v3.6"}}});
    EXPECT_EQ(answer["task"], "T-1");
    EXPECT_EQ(answer["state"], "asked");
    EXPECT_EQ(answer["question"], 1);
    EXPECT_NE(answer["next"].get<std::string>().find("Do not wait"), std::string::npos);
    EXPECT_GT(world.refreshes(), before);
    ASSERT_EQ(world.list->openQuestions().size(), 1U);
    EXPECT_EQ(world.list->openQuestions()[0].options, (std::vector<std::string>{"main", "v3.6"}));
    EXPECT_TRUE(world.list->get(1)->needsOwner);
    // The same open question again is one question. A question with no options takes an answer in words.
    EXPECT_EQ(
        world.nocti.ask({{"task", "T-1"}, {"question", "Which base?"}, {"options", {"main", "v3.6"}}})["question"], 1);
    EXPECT_EQ(world.nocti.ask({{"task", "T-1"}, {"question", "Which name?"}})["question"], 2);
    EXPECT_EQ(world.list->openQuestions().size(), 2U);

    // Only the bot that has the task asks, and a question has its limits.
    const std::vector<std::pair<Json, std::string>> wrong = {
        {{{"task", "T-1"}}, "question is needed"},
        {{{"question", "x"}}, "task is the id"},
        {{{"task", "T-1"}, {"question", std::string(TaskTools::QuestionBytes + 1, 'x')}}, "longer than 2000 bytes"},
        {{{"task", "T-1"}, {"question", "x"}, {"options", "main"}}, "options is not a list"},
        {{{"task", "T-1"}, {"question", "x"}, {"options", {"a", 7}}}, "an option is a text"},
        {{{"task", "T-1"}, {"question", "x"}, {"options", {"a", ""}}}, "an option is a text"},
        {{{"task", "T-1"}, {"question", "x"}, {"options", {std::string(TaskTools::OptionBytes + 1, 'x')}}},
         "an option is a text"},
        {{{"task", "T-1"}, {"question", "x"}, {"options", Json::array({"1", "2", "3", "4", "5", "6", "7", "8", "9"})}},
         "8 options at most"},
    };
    for (const auto& [arguments, said] : wrong)
        EXPECT_NE(failure([&] {
                      world.nocti.ask(arguments);
                  }).find(said),
                  std::string::npos)
            << said;
    EXPECT_NE(failure([&] {
                  world.phee.ask({{"task", "T-1"}, {"question", "Mine?"}});
              }).find("phee does not have T-1"),
              std::string::npos);
    EXPECT_EQ(world.list->openQuestions().size(), 2U);
}

TEST(TaskTools, AnAnswerReachesTheSessionOfItsBotOnce)
{
    World world;
    world.nocti.open({{"request", "fix the tab bar"}, {"directory", world.worktree}});
    world.nocti.ask({{"task", "T-1"}, {"question", "Which base?"}, {"options", {"main", "v3.6"}}});
    std::vector<std::pair<std::string, std::map<std::string, std::string>>> told;
    const TaskTools::Tell tell = [&](const std::string& content, std::map<std::string, std::string> meta) {
        told.emplace_back(content, std::move(meta));
    };
    // No answer yet: nothing for the session. The session of another bot never gets it.
    EXPECT_EQ(world.nocti.deliverAnswers(tell), 0);
    world.list->answerQuestion(1, "v3.6");
    EXPECT_EQ(world.phee.deliverAnswers(tell), 0);
    EXPECT_TRUE(told.empty());
    EXPECT_EQ(world.nocti.deliverAnswers(tell), 1);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].first, "The owner answered the question of T-1 (\"Which base?\"): v3.6");
    EXPECT_EQ(told[0].second,
              (std::map<std::string, std::string>{{"kind", "answer"}, {"task", "T-1"}, {"question", "1"}}));
    EXPECT_EQ(world.nocti.deliverAnswers(tell), 0);
    EXPECT_EQ(told.size(), 1U);
    // A session that ends while it gets the answer gets it again: the answer counts only after the event.
    world.nocti.ask({{"task", "T-1"}, {"question", "Which name?"}});
    world.list->answerQuestion(1, "panel");
    EXPECT_EQ(world.nocti.deliverAnswers([](const std::string&, std::map<std::string, std::string>) {
        throw std::runtime_error("the session ended");
    }),
              0);
    EXPECT_EQ(world.nocti.deliverAnswers(tell), 1);
    EXPECT_EQ(told.back().second.at("question"), "2");
    EXPECT_EQ(world.nocti.deliverAnswers({}), 0);
}

TEST(TaskTools, AListThatCannotOpenGivesNoAnswersAndDoesNotThrow)
{
    World world;
    TaskTools broken(
        world.optionsOf("nocti", "claude-1"),
        []() -> std::shared_ptr<TaskList> {
            throw TaskError("the task list: no file");
        },
        nullptr);
    int told = 0;
    // One error is one log line, not one each tick.
    testing::internal::CaptureStderr();
    for (int i = 0; i < 3; ++i)
        EXPECT_EQ(broken.deliverAnswers([&](const std::string&, std::map<std::string, std::string>) {
            ++told;
        }),
                  0);
    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_EQ(told, 0);
    const auto first = logged.find("the answers of the task list: the task list: no file");
    ASSERT_NE(first, std::string::npos) << logged;
    EXPECT_EQ(logged.find("the answers of the task list", first + 1), std::string::npos) << logged;
}

TEST(TaskTools, GoalSetsTheGoalsOfATaskOfTheBot)
{
    World world;
    world.nocti.open({{"request", "add the parser"}, {"directory", world.worktree}});
    const std::size_t before = world.refreshes();
    Json answer = world.nocti.goal({{"task", "T-1"}, {"goals", {"it builds", "the parser has a test"}}});
    EXPECT_EQ(answer, (Json{{"task", "T-1"}, {"goals", 2}, {"verify", false}}));
    EXPECT_GT(world.refreshes(), before);
    ASSERT_EQ(world.list->goals(1).size(), 2U);
    EXPECT_EQ(world.list->goals(1)[1].text, "the parser has a test");
    // The verifier is opt-in for each task. Without the key it stays as it is.
    answer = world.nocti.goal({{"task", "T-1"}, {"goals", {"it builds"}}, {"verify", true}});
    EXPECT_EQ(answer["verify"], true);
    EXPECT_EQ(world.nocti.goal({{"task", "T-1"}, {"goals", {"it builds"}}})["verify"], true);
    EXPECT_EQ(world.nocti.goal({{"task", "T-1"}, {"goals", {"it builds"}}, {"verify", false}})["verify"], false);
    // A report of a task that the verifier checks says what comes next.
    world.nocti.goal({{"task", "T-1"}, {"goals", {"it builds"}}, {"verify", true}});
    EXPECT_NE(world.nocti.report({{"task", "T-1"}, {"text", "done"}})["next"].get<std::string>().find("verdict"),
              std::string::npos);

    const std::vector<std::pair<Json, std::string>> wrong = {
        {{{"task", "T-1"}}, "goals is needed"},
        {{{"task", "T-1"}, {"goals", Json::array()}}, "goals is needed"},
        {{{"task", "T-1"}, {"goals", "it builds"}}, "goals is needed"},
        {{{"task", "T-1"}, {"goals", {"a", 7}}}, "a goal is a text"},
        {{{"task", "T-1"}, {"goals", {std::string(TaskTools::GoalBytes + 1, 'x')}}}, "a goal is a text"},
        {{{"task", "T-1"}, {"goals", Json::array({"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"})}},
         "10 goals at most"},
        {{{"task", "T-1"}, {"goals", {"a"}}, {"verify", "yes"}}, "verify is true or false"},
        {{{"task", "T-9"}, {"goals", {"a"}}}, "T-9 is not in the task list"},
    };
    for (const auto& [arguments, said] : wrong)
        EXPECT_NE(failure([&] {
                      world.nocti.goal(arguments);
                  }).find(said),
                  std::string::npos)
            << said;
    EXPECT_NE(failure([&] {
                  world.phee.goal({{"task", "T-1"}, {"goals", {"mine"}}});
              }).find("phee does not have T-1"),
              std::string::npos);
    EXPECT_EQ(world.list->goals(1).size(), 1U);
    // The limits themselves pass: 10 goals, and 500 bytes.
    Json ten = Json::array();
    for (int i = 1; i <= 10; ++i)
        ten.push_back("goal " + std::to_string(i));
    ten[9] = std::string(TaskTools::GoalBytes, 'g');
    EXPECT_EQ(world.nocti.goal({{"task", "T-1"}, {"goals", ten}})["goals"], 10);
    // A task that is open again, and a task that ended, take no goals from the bot.
    world.list->give(1, "phee");
    world.list->give(1, "nocti");
    EXPECT_NE(failure([&] {
                  world.nocti.goal({{"task", "T-1"}, {"goals", {"again"}}});
              }).find("nocti does not have T-1"),
              std::string::npos);
    world.list->claim(1, "nocti", "claude-1");
    world.list->finish(1, "nocti", "done");
    EXPECT_NE(failure([&] {
                  world.nocti.goal({{"task", "T-1"}, {"goals", {"again"}}});
              }).find("nocti does not have T-1"),
              std::string::npos);
    EXPECT_EQ(world.list->goals(1).size(), 10U);
}

TEST(TaskTools, TheVerifierRunsAfterTheReportAndTheBotHearsTheVerdict)
{
    World world;
    world.list->registerBot({"nocti", "claude-1", "claude", "", "", "", 0, {}, 0, "/home/owner/.claude-nocti"});
    world.list->registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, "/home/owner/.claude-phee"});
    std::mutex mutex;
    std::vector<ProcessRequest> requests;
    std::string output =
        R"({"run": "run-mark", "goals": [{"goal": 1, "verdict": "met"}, {"goal": 2, "verdict": "not met", "note": "no test"}]})";
    TaskTools::Options options = world.optionsOf("nocti", "claude-1");
    VerifierSources sources;
    sources.run = [&](const ProcessRequest& request) {
        const std::lock_guard lock(mutex);
        ProcessResult result;
        result.started = true;
        result.status = 0;
        // The commands of the evidence (git, gh) print nothing here.
        if (request.argv.at(0) != "claude")
            return result;
        requests.push_back(request);
        result.output = output;
        return result;
    };
    sources.usageOf = [](const BotRow&) {
        return Usage{};
    };
    sources.environment = [] {
        return std::vector<std::string>{"PATH=/usr/bin"};
    };
    sources.token = [] {
        return std::string("run-mark");
    };
    options.verifier = sources;
    TaskTools tools(options, world.opener(), &world.fleet);
    std::vector<std::pair<std::string, std::map<std::string, std::string>>> told;
    const auto tell = [&](const std::string& content, std::map<std::string, std::string> meta) {
        told.emplace_back(content, std::move(meta));
    };

    tools.open({{"request", "add the parser"}, {"directory", world.worktree}});
    tools.goal({{"task", "T-1"}, {"goals", {"it builds", "the parser has a test"}}, {"verify", true}});
    // No report yet: nothing to check.
    EXPECT_FALSE(tools.startVerifier());
    tools.report({{"task", "T-1"}, {"text", "Done."}});
    EXPECT_TRUE(tools.startVerifier());
    tools.joinVerifier();
    EXPECT_FALSE(tools.startVerifier()) << "one run for one report";
    // The same report text again starts no run, and the answer of the tool says so.
    EXPECT_NE(tools.report({{"task", "T-1"}, {"text", "Done."}})["next"].get<std::string>().find("no new check starts"),
              std::string::npos);
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests[0].directory, world.worktree);
    EXPECT_EQ(requests[0].environment.back(), "CLAUDE_CONFIG_DIR=/home/owner/.claude-phee");
    EXPECT_EQ(world.list->get(1)->verifyRun, TaskList::runOf(*world.list->report(1)));

    EXPECT_EQ(tools.deliverVerdicts(tell), 1);
    EXPECT_EQ(tools.deliverVerdicts(tell), 0);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].first,
              "The verifier checked T-1: 1 of 2 goals are met. Not met: goal 2 (no test). Correct the "
              "work, then send a new report with task_report.");
    EXPECT_EQ(told[0].second,
              (std::map<std::string, std::string>{{"kind", "verdict"}, {"task", "T-1"}, {"result", "not met"}}));
    // The verdict of a task of another bot is not for this session, and tools with no verifier start none.
    EXPECT_EQ(world.phee.deliverVerdicts(tell), 0);
    EXPECT_FALSE(world.nocti.startVerifier());

    // A failed check says that no goal counts as met.
    world.list->failVerification(1, "manual-1", "the verifier ended with the exit status 1", "phee");
    EXPECT_EQ(tools.deliverVerdicts(tell), 1);
    EXPECT_EQ(told.back().first,
              "The verifier could not check T-1: the verifier ended with the exit status 1. No goal counts as met.");
    EXPECT_EQ(told.back().second.at("result"), "failed");
    // The third run in a row with a goal not met says that the task waits for the owner.
    const std::vector<Goal> bad = {{1, "", "met", ""}, {2, "", "not met", "no test"}};
    world.list->setVerdicts(1, "manual-2", bad, "phee");
    world.list->setVerdicts(1, "manual-3", bad, "phee");
    EXPECT_EQ(tools.deliverVerdicts(tell), 1);
    EXPECT_NE(told.back().first.find("This is run 3 in a row with a goal not met: the task waits for the owner."),
              std::string::npos)
        << told.back().first;
    // Every goal met.
    world.list->setVerdicts(1, "manual-4", {{1, "", "met", ""}, {2, "", "met", ""}}, "phee");
    EXPECT_EQ(tools.deliverVerdicts(tell), 1);
    EXPECT_EQ(told.back().first, "The verifier checked T-1: 2 of 2 goals are met.");
    EXPECT_EQ(tools.deliverVerdicts({}), 0);
}

TEST(TaskTools, AVerifierRunThatStillRunsStopsWithTheTools)
{
    World world;
    world.list->registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, DefaultConfigDir});
    std::atomic<bool> running{false};
    std::atomic<bool> stopped{false};
    {
        TaskTools::Options options = world.optionsOf("nocti", "claude-1");
        VerifierSources sources;
        sources.run = [&](const ProcessRequest& request) {
            ProcessResult result;
            result.started = true;
            // The commands of the evidence end at once. The run of the verifier goes on.
            if (request.argv.at(0) != "claude") {
                result.status = 0;
                return result;
            }
            running = true;
            // As the real runner does: it ends when the cancel flag is set.
            while (!request.cancel->load())
                std::this_thread::yield();
            stopped = true;
            result.late = true;
            return result;
        };
        options.verifier = sources;
        TaskTools tools(options, world.opener(), nullptr);
        tools.open({{"request", "add the parser"}, {"directory", world.worktree}});
        tools.goal({{"task", "T-1"}, {"goals", {"it builds"}}, {"verify", true}});
        tools.report({{"task", "T-1"}, {"text", "Done."}});
        ASSERT_TRUE(tools.startVerifier());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!running && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        ASSERT_TRUE(running) << "the run did not reach its program";
        EXPECT_FALSE(tools.startVerifier()) << "one run at a time";
    }
    EXPECT_TRUE(stopped);
    // A stop is no check: nothing is written, and the next session of the bot runs the verifier.
    EXPECT_EQ(world.list->get(1)->verifyState, "");
    EXPECT_EQ(world.list->verifyDue("nocti").size(), 1U);
}

TEST(TaskTools, AStopWhileTheEvidenceIsReadStartsNoVerifier)
{
    World world;
    world.list->registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, DefaultConfigDir});
    std::atomic<bool> reading{false};
    std::mutex mutex;
    std::vector<std::string> programs;
    {
        TaskTools::Options options = world.optionsOf("nocti", "claude-1");
        VerifierSources sources;
        sources.run = [&](const ProcessRequest& request) {
            {
                const std::lock_guard lock(mutex);
                programs.push_back(request.argv.at(0));
            }
            reading = true;
            // A command of the evidence that still runs when the tools go.
            while (!request.cancel->load())
                std::this_thread::yield();
            ProcessResult result;
            result.started = true;
            result.late = true;
            return result;
        };
        options.verifier = sources;
        TaskTools tools(options, world.opener(), nullptr);
        tools.open({{"request", "add the parser"}, {"directory", world.worktree}});
        tools.goal({{"task", "T-1"}, {"goals", {"it builds"}}, {"verify", true}});
        tools.report({{"task", "T-1"}, {"text", "Done."}});
        ASSERT_TRUE(tools.startVerifier());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!reading && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        ASSERT_TRUE(reading) << "the run did not reach its first command";
    }
    const std::lock_guard lock(mutex);
    ASSERT_FALSE(programs.empty());
    for (const auto& program : programs)
        EXPECT_NE(program, "claude");
    EXPECT_EQ(world.list->get(1)->verifyState, "");
    EXPECT_EQ(world.list->verifyDue("nocti").size(), 1U);
}

TEST(TaskTools, ExplicitUmbrellaManifestOverridesDefaultWorkRoot)
{
    World world;
    // The default work-root points to pw, while ScarletNX has its own .nocti-umbrella.json manifest.
    world.list->setSetting("work-root", (world.path / "pw").string());
    world.write("scarlet/.nocti-umbrella.json",
                R"({"name":"ScarletNX","work_policy":"worktree-only","worktree_dir":".worktrees"})");
    world.write("scarlet/.worktrees/ps3-fix/xspe/.agents/skills.json", "{}");
    world.write("scarlet/.worktrees/ps3-fix-2/xspe/.agents/skills.json", "{}");
    world.write("scarlet/xspe/.agents/skills.json", "{}");
    const std::string wt1 = (world.path / "scarlet/.worktrees/ps3-fix/xspe").string();
    const std::string wt2 = (world.path / "scarlet/.worktrees/ps3-fix-2/xspe").string();
    const std::string top = (world.path / "scarlet/xspe").string();

    world.agent = "agy";
    world.list->add({"boot ps3 game", wt1, "", "", "", {}, "cli", "", false});
    const Json claimed = world.phee.claim({{"task", "T-1"}});
    EXPECT_EQ(claimed["state"], "claimed");
    EXPECT_EQ(claimed["directory"], wt1);

    // Updating the directory to another worktree in the same umbrella passes, while top checkout fails.
    const Json updated = world.phee.update({{"task", "T-1"}, {"state", "working"}, {"directory", wt2}});
    EXPECT_EQ(updated["state"], "working");
    EXPECT_EQ(updated["directory"], wt2);
    EXPECT_NE(failure([&] {
                  world.phee.update({{"task", "T-1"}, {"directory", top}});
              }).find("main checkout of xspe"),
              std::string::npos);

    // Explicit NOCTI_WORK_ROOT (options.root) is also overridden by .nocti-umbrella.json, including in open().
    TaskTools::Options rootedOptions = world.optionsOf("phee", "agy-2");
    rootedOptions.root = (world.path / "pw").string();
    TaskTools rooted(rootedOptions, world.opener(), nullptr);
    const Json opened = rooted.open({{"request", "add ps3 syscalls"}, {"directory", wt1}});
    EXPECT_EQ(opened["state"], "claimed");
    EXPECT_EQ(opened["directory"], wt1);

    // A malformed .nocti-umbrella.json fails closed instead of falling back to work-root.
    world.write("broken/.nocti-umbrella.json", "{not valid json");
    world.write("broken/.worktrees/t1/repo/.agents/skills.json", "{}");
    const std::string brokenWt = (world.path / "broken/.worktrees/t1/repo").string();
    const Task brokenTask = world.list->add({"broken umbrella task", brokenWt, "", "", "", {}, "cli", "", false});
    EXPECT_NE(failure([&] {
                  rooted.claim({{"task", brokenTask.name()}});
              }).find("invalid .nocti-umbrella.json"),
              std::string::npos);
}

TEST(TaskTools, PinnedWorkerTaskShowsItsOwnTaskInPaneHeader)
{
    World world;
    // Primary session holds T-1, while the worker pane is pinned to T-2 (even while T-2 starts open).
    world.nocti.open({{"request", "primary task"}, {"directory", world.worktree}});
    world.list->add({"worker task", world.worktree, "", "", "", {}, "cli", "", false});

    std::mutex mutex;
    std::vector<std::vector<std::string>> workerCalls;
    Fleet workerFleet(false, "9", [&](const std::vector<std::string>& argv) -> std::optional<std::string> {
        const std::lock_guard lock(mutex);
        workerCalls.push_back(argv);
        return std::nullopt;
    });
    TaskTools::Options options = world.optionsOf("nocti", "claude-1");
    options.pinnedTask = 2;
    TaskTools worker(options, world.opener(), &workerFleet);

    worker.showTask();
    workerFleet.join();
    ASSERT_EQ(workerCalls.size(), 1U);
    EXPECT_NE(std::find(workerCalls.back().begin(), workerCalls.back().end(), "agent_x_task=T-2"),
              workerCalls.back().end());

    // Claiming T-2 keeps T-2 in the worker header. Finishing T-2 clears it without switching to T-1.
    worker.claim({{"task", "T-2"}});
    workerFleet.join();
    ASSERT_EQ(workerCalls.size(), 2U);
    EXPECT_NE(std::find(workerCalls.back().begin(), workerCalls.back().end(), "agent_x_task=T-2"),
              workerCalls.back().end());

    worker.finish({{"task", "T-2"}, {"result", "done"}});
    workerFleet.join();
    ASSERT_EQ(workerCalls.size(), 3U);
    EXPECT_NE(std::find(workerCalls.back().begin(), workerCalls.back().end(), "agent_x_task="),
              workerCalls.back().end());
}
