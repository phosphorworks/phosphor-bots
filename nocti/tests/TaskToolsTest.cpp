// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TaskTools.h"

#include "TestDir.h"

#include <gtest/gtest.h>

#include <mutex>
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
