// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Tasks.h"

#include "TestDir.h"

#include <gtest/gtest.h>

#include <sqlite3.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace Nocti;

namespace {

NewTask request(const std::string& text, const std::string& bot = {})
{
    NewTask task;
    task.request = text;
    task.bot = bot;
    task.source = "cli";
    return task;
}

/// Runs @p work in a child process and gives its exit status.
template<typename Work>
pid_t inChild(Work work)
{
    const pid_t child = ::fork();
    if (child == 0)
        ::_exit(work());
    return child;
}

int statusOf(pid_t child)
{
    int status = 0;
    ::waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 100 + WTERMSIG(status);
}

} // namespace

TEST(Tasks, AddedTasksAreOpenAndNumbered)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"), [] {
        return 1000;
    });
    const Task one = list.add(request("check the build"));
    const Task two = list.add(request("write the page", "aster"));
    EXPECT_EQ(one.name(), "T-1");
    EXPECT_EQ(two.name(), "T-2");
    EXPECT_EQ(one.state, "open");
    EXPECT_EQ(two.bot, "aster");
    EXPECT_EQ(one.created, 1000);
    EXPECT_EQ(list.list("active").size(), 2U);
    EXPECT_EQ(list.events(1).front().kind, "opened");
    EXPECT_THROW(list.add(request("")), TaskError);
    EXPECT_EQ(parseTaskName("T-41"), 41);
    EXPECT_EQ(parseTaskName("41"), 41);
    EXPECT_FALSE(parseTaskName("T-"));
    EXPECT_FALSE(parseTaskName("T-4x"));
    EXPECT_FALSE(parseTaskName("0"));
}

TEST(Tasks, TheFileIsInWalModeAndTheFolderIsPrivate)
{
    const TestDir dir("tasks");
    {
        TaskList list(dir.file("shared/tasks.db"));
        list.add(request("x"));
        EXPECT_TRUE(std::filesystem::exists(dir.file("shared/tasks.db-wal")));
    }
    const auto others = std::filesystem::perms::group_all | std::filesystem::perms::others_all;
    EXPECT_EQ(std::filesystem::status(dir.path / "shared").permissions() & others, std::filesystem::perms::none);
    EXPECT_EQ(std::filesystem::status(dir.path / "shared/tasks.db").permissions() & others,
              std::filesystem::perms::none);
    // In a folder that was there, with any mode, the file is still only the user's.
    dir.dir("open");
    std::filesystem::permissions(dir.path / "open", std::filesystem::perms::all);
    {
        TaskList list(dir.file("open/tasks.db"));
    }
    EXPECT_EQ(std::filesystem::status(dir.path / "open/tasks.db").permissions() & others, std::filesystem::perms::none);
}

TEST(Tasks, TaskClaimHasOneWinner)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    constexpr int Rounds = 20;
    {
        TaskList list(path);
        for (int i = 0; i < Rounds; ++i)
            list.add(request("a task"));
    }
    // Two processes, each with its own connection, claim every task as fast as they can. A pipe starts them
    // together. The exit status of each is the count of the claims it won.
    int gate[2];
    ASSERT_EQ(::pipe(gate), 0);
    const auto claimer = [&](const std::string& bot) {
        return inChild([&, bot] {
            ::close(gate[1]);
            TaskList list(path);
            char go = 0;
            if (::read(gate[0], &go, 1) < 0)
                return 99;
            int won = 0;
            for (int id = 1; id <= Rounds; ++id) {
                try {
                    won += list.claim(id, bot, "account-" + bot) ? 1 : 0;
                } catch (const TaskError&) {
                }
            }
            return won;
        });
    };
    const pid_t first = claimer("nocti");
    const pid_t second = claimer("phee");
    ::close(gate[0]);
    ::close(gate[1]); // both read the end of the pipe at the same time
    const int wonFirst = statusOf(first);
    const int wonSecond = statusOf(second);
    EXPECT_EQ(wonFirst + wonSecond, Rounds);
    TaskList list(path);
    int nocti = 0;
    int phee = 0;
    for (const auto& task : list.list("all")) {
        EXPECT_EQ(task.state, "claimed");
        EXPECT_EQ(task.account, "account-" + task.bot);
        nocti += task.bot == "nocti";
        phee += task.bot == "phee";
        // One claim in the log for each task.
        int claims = 0;
        for (const auto& event : list.events(task.id))
            claims += event.kind == "claimed";
        EXPECT_EQ(claims, 1);
    }
    EXPECT_EQ(nocti, wonFirst);
    EXPECT_EQ(phee, wonSecond);
}

TEST(Tasks, AClaimIsForOneBot)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("any bot"));
    list.add(request("for aster", "aster"));
    EXPECT_TRUE(list.claim(1, "nocti", "claude-1", "/work"));
    EXPECT_EQ(list.get(1)->directory, "/work");
    EXPECT_FALSE(list.claim(1, "nocti", "claude-1")); // a repeat
    EXPECT_EQ(list.get(1)->directory, "/work");
    EXPECT_THROW(list.claim(1, "phee", "claude-2"), TaskError);
    EXPECT_THROW(list.claim(2, "phee", "claude-2"), TaskError);
    EXPECT_EQ(list.get(2)->state, "open");
    EXPECT_TRUE(list.claim(2, "aster", "agy"));
    EXPECT_THROW(list.claim(9, "nocti", "claude-1"), TaskError);
    list.finish(1, "nocti", "done");
    EXPECT_THROW(list.claim(1, "nocti", "claude-1"), TaskError);
}

TEST(Tasks, ARepeatedChangeIsANoOp)
{
    const TestDir dir("tasks");
    std::int64_t clock = 100;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    list.add(request("a task"));
    list.claim(1, "nocti", "claude-1");
    TaskChange change;
    change.state = "working";
    change.progress = "half";
    change.prs = {"workspace#70"};
    list.update(1, "nocti", change);
    const auto eventsBefore = list.events(1).size();
    clock = 200;
    const Task again = list.update(1, "nocti", change);
    EXPECT_EQ(again.updated, 100); // nothing was written
    EXPECT_EQ(again.prs, std::vector<std::string>{"workspace#70"});
    EXPECT_EQ(list.events(1).size(), eventsBefore);

    list.setReport(1, "nocti", "the report");
    list.setReport(1, "nocti", "the report");
    list.setGoals(1, {"one", "two"});
    list.setGoals(1, {"one", "two"});
    const auto afterReports = list.events(1).size();
    EXPECT_EQ(afterReports, eventsBefore + 2);

    list.finish(1, "nocti", "done");
    clock = 300;
    const Task done = list.finish(1, "nocti", "done");
    EXPECT_EQ(done.finished, 200);
    EXPECT_THROW(list.finish(1, "nocti", "failed"), TaskError);
    EXPECT_EQ(list.cancel(1).state, "done"); // an ended task stays as it ended
    EXPECT_EQ(list.events(1).size(), afterReports + 1);

    // The owner's changes: a repeat of a route or a give writes no second line.
    list.add(request("another"));
    list.route(2, "big");
    list.give(2, "aster");
    const auto ownerEvents = list.events(2).size();
    list.route(2, "big");
    list.give(2, "aster");
    EXPECT_EQ(list.events(2).size(), ownerEvents);

    list.setSetting("usage-stop", "90");
    list.setSetting("usage-stop", "90");
    EXPECT_EQ(list.setting("usage-stop"), "90");
    list.setCooldown("phee", 500, "a rate limit");
    list.setCooldown("phee", 500, "a rate limit");
    EXPECT_EQ(list.notices().size(), 1U);
}

TEST(Tasks, OnlyTheBotThatHasATaskChangesIt)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task"));
    TaskChange change;
    change.state = "working";
    EXPECT_THROW(list.update(1, "nocti", change), TaskError); // not claimed
    list.claim(1, "nocti", "claude-1");
    EXPECT_THROW(list.update(1, "phee", change), TaskError);
    EXPECT_THROW(list.finish(1, "phee", "done"), TaskError);
    EXPECT_THROW(list.setReport(1, "phee", "x"), TaskError);
    change.state = "done";
    EXPECT_THROW(list.update(1, "nocti", change), TaskError);
    EXPECT_THROW(list.finish(1, "nocti", "open"), TaskError);
    EXPECT_EQ(list.get(1)->state, "claimed");
}

TEST(Tasks, ACrashBetweenTwoWritesLeavesAConsistentRow)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    {
        TaskList list(path);
        list.add(request("a task"));
    }
    // The child dies after the claim's UPDATE and its event line, before the COMMIT.
    const pid_t child = inChild([&] {
        TaskList list(path);
        list.beforeCommit = [] {
            ::_exit(7);
        };
        list.claim(1, "nocti", "claude-1");
        return 0;
    });
    ASSERT_EQ(statusOf(child), 7);
    TaskList list(path);
    const Task task = *list.get(1);
    EXPECT_EQ(task.state, "open");
    EXPECT_EQ(task.bot, "");
    EXPECT_EQ(task.claimed, 0);
    EXPECT_EQ(list.events(1).size(), 1U); // only "opened"
    // The list still takes the claim.
    EXPECT_TRUE(list.claim(1, "phee", "claude-2"));
    EXPECT_EQ(list.events(1).size(), 2U);
}

TEST(Tasks, AHandOffGivesAnOpenTaskItsBotAndItsDirectory)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask routed = request("a task");
    routed.size = "small";
    routed.routeStep = "model";
    routed.routeProbability = 0.9;
    list.add(routed);
    list.setReason(1, "no Claude bot is free");
    Task task = list.handOff(1, "nocti", "/work/workspace", "small");
    EXPECT_EQ(task.state, "open");
    EXPECT_EQ(task.bot, "nocti");
    EXPECT_EQ(task.directory, "/work/workspace");
    EXPECT_EQ(task.reason, "");
    // What decided the route stays.
    EXPECT_EQ(task.routeStep, "model");
    EXPECT_DOUBLE_EQ(*task.routeProbability, 0.9);
    // A repeat changes nothing, and the task is not for another bot.
    const auto events = list.events(1).size();
    EXPECT_EQ(list.handOff(1, "nocti", "/work/workspace", "small").bot, "nocti");
    EXPECT_EQ(list.events(1).size(), events);
    EXPECT_THROW(list.handOff(1, "phee", "/work/workspace", "small"), TaskError);
    EXPECT_THROW(list.handOff(1, "", "/work/workspace", "small"), TaskError);
    // The bot claims it as any task for it. After that, no hand-off.
    EXPECT_TRUE(list.claim(1, "nocti", "claude-1"));
    EXPECT_THROW(list.handOff(1, "nocti", "/work/other", "small"), TaskError);
    EXPECT_THROW(list.handOff(7, "nocti", "/work/workspace", "small"), TaskError);
}

TEST(Tasks, OneMessageOpensOneTask)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask routed = request("a task");
    routed.source = "tavi";
    routed.origin = "50/1001";
    routed.once = true;
    EXPECT_EQ(list.add(routed).id, 1);
    // The same message again, after a crash of the router: the task that there is.
    EXPECT_EQ(list.add(routed).id, 1);
    EXPECT_EQ(list.list("all").size(), 1U);
    EXPECT_EQ(list.events(1).size(), 1U);
    // Another message, another source, and a task with no origin are tasks of their own.
    routed.origin = "50/1002";
    EXPECT_EQ(list.add(routed).id, 2);
    routed.source = "nocti";
    EXPECT_EQ(list.add(routed).id, 3);
    EXPECT_EQ(list.add(request("from the shell")).id, 4);
    EXPECT_EQ(list.add(request("from the shell")).id, 5);
    // Without the mark, a bot opens two tasks for one message (task_open).
    routed.once = false;
    EXPECT_EQ(list.add(routed).id, 6);
    EXPECT_EQ(list.add(routed).id, 7);
}

TEST(Tasks, AGiveToTheBotOfAHandOffIsWritten)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask small = request("a task");
    small.size = "small";
    small.routeStep = "model";
    list.add(small);
    list.handOff(1, "nocti", "/work/workspace", "small");
    // The owner gives the task to the bot that the router chose: now it is the owner's choice.
    EXPECT_EQ(list.give(1, "nocti").routeStep, "owner");
    EXPECT_EQ(list.events(1, 1).back().kind, "given");
    // A repeat changes nothing, and a task that the bot has stays as it is.
    const auto events = list.events(1).size();
    list.give(1, "nocti");
    EXPECT_EQ(list.events(1).size(), events);
    EXPECT_TRUE(list.claim(1, "nocti", "claude-1"));
    EXPECT_EQ(list.give(1, "nocti").state, "claimed");
}

TEST(Tasks, TheUsageStopIsANumberAlsoWhenTheRowIsWrong)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    TaskList list(path);
    EXPECT_EQ(list.usageStop(), 95);
    list.setSetting("usage-stop", "80");
    EXPECT_EQ(list.usageStop(), 80);
    // A row that another program wrote: a value that is no percentage counts as the default.
    for (const char* wrong : {"500", "-5", "50x", ""}) {
        sqlite3* db = nullptr;
        ASSERT_EQ(sqlite3_open(path.c_str(), &db), SQLITE_OK);
        const std::string sql = std::string("UPDATE settings SET value = '") + wrong + "' WHERE key = 'usage-stop'";
        ASSERT_EQ(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(db);
        EXPECT_EQ(list.usageStop(), 95) << wrong;
    }
}

TEST(Tasks, AHandOffIsRefusedWhenTheListChangedSinceTheRouterLooked)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask small = request("first");
    small.size = "small";
    list.add(small);
    list.add(small);
    // The owner routed the task since: the bot of a small task does not get a big one.
    list.route(1, "big");
    EXPECT_THROW(list.handOff(1, "nocti", "/work/workspace", "small"), TaskError);
    EXPECT_EQ(list.handOff(1, "aster", "/work/workspace", "big").bot, "aster");
    // A bot that has a task that is not ended gets no second one.
    list.handOff(2, "nocti", "/work/workspace", "small");
    NewTask third = request("third");
    third.size = "small";
    list.add(third);
    EXPECT_THROW(list.handOff(3, "nocti", "/work/workspace", "small"), TaskError);
    EXPECT_TRUE(list.claim(2, "nocti", "claude-1"));
    list.finish(2, "nocti", "done");
    EXPECT_EQ(list.handOff(3, "nocti", "/work/workspace", "small").bot, "nocti");
}

TEST(Tasks, AHandOffThatTheBotNeverHeardOfIsTakenBack)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask small = request("a task");
    small.size = "small";
    list.add(small);
    list.handOff(1, "nocti", "/work/workspace", "small");
    // Another bot's name changes nothing.
    EXPECT_FALSE(list.takeBack(1, "phee", "no post"));
    EXPECT_EQ(list.get(1)->bot, "nocti");
    EXPECT_TRUE(list.takeBack(1, "nocti", "no post"));
    EXPECT_EQ(list.get(1)->bot, "");
    EXPECT_EQ(list.get(1)->reason, "no post");
    EXPECT_EQ(list.get(1)->state, "open");
    const auto events = list.events(1).size();
    list.takeBack(1, "nocti", "no post");
    EXPECT_EQ(list.events(1).size(), events);
    // A task that the bot claimed stays its own.
    list.handOff(1, "nocti", "/work/workspace", "small");
    EXPECT_TRUE(list.claim(1, "nocti", "claude-1"));
    list.takeBack(1, "nocti", "no post");
    EXPECT_EQ(list.get(1)->bot, "nocti");
    EXPECT_EQ(list.get(1)->state, "claimed");
}

TEST(Tasks, TheNoticeOfAWaitClosesWhenTheTaskGetsABotOrEnds)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask small = request("a task");
    small.size = "small";
    for (int i = 0; i < 4; ++i)
        list.add(small);
    for (int id = 1; id <= 4; ++id)
        list.notice("usage", "it waits", id, {}, "wait-T-" + std::to_string(id));
    // A notice with no key is no notice of a wait: it stays.
    list.notice("route", "a plain notice", 1);
    EXPECT_EQ(list.notices().size(), 5U);
    list.handOff(1, "nocti", "/work/workspace", "small");
    EXPECT_EQ(list.notices().size(), 4U);
    list.claim(2, "phee", "claude-2");
    EXPECT_EQ(list.notices().size(), 3U);
    list.give(3, "aster");
    EXPECT_EQ(list.notices().size(), 2U);
    list.cancel(4);
    const auto left = list.notices();
    ASSERT_EQ(left.size(), 1U);
    EXPECT_EQ(left[0].text, "a plain notice");
}

TEST(Tasks, TheOwnerRoutesGivesAndCancels)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task", "nocti"));
    Task task = list.route(1, "big");
    EXPECT_EQ(task.size, "big");
    EXPECT_EQ(task.routeStep, "owner");
    EXPECT_EQ(task.bot, ""); // open: the route is decided again
    EXPECT_THROW(list.route(1, "huge"), TaskError);
    list.claim(1, "nocti", "claude-1");
    task = list.give(1, "aster");
    EXPECT_EQ(task.state, "open");
    EXPECT_EQ(task.bot, "aster");
    EXPECT_EQ(task.account, "");
    EXPECT_THROW(list.claim(1, "nocti", "claude-1"), TaskError);
    task = list.cancel(1);
    EXPECT_EQ(task.state, "failed");
    EXPECT_EQ(task.reason, "canceled");
    EXPECT_THROW(list.give(1, "phee"), TaskError);
    EXPECT_THROW(list.route(1, "small"), TaskError);
    EXPECT_TRUE(list.list("active").empty());
    EXPECT_EQ(list.list("today", 0).size(), 1U);
    EXPECT_THROW(list.list("soon"), TaskError);
}

TEST(Tasks, AReasonStaysOnlyWhileTheTaskIsOpen)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task"));
    list.setReason(1, "no .claude setup");
    EXPECT_EQ(list.get(1)->reason, "no .claude setup");
    list.claim(1, "nocti", "claude-1");
    EXPECT_EQ(list.get(1)->reason, "");
    list.setReason(1, "late");
    EXPECT_EQ(list.get(1)->reason, "");
}

TEST(Tasks, QuestionsWaitForTheOwnerAndReachTheBotOnce)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task"));
    EXPECT_THROW(list.ask(1, "aster", "Which one?", {}), TaskError);
    list.claim(1, "aster", "agy");
    const Question first = list.ask(1, "aster", "Which one?", {"a", "b"});
    EXPECT_EQ(list.ask(1, "aster", "Which one?", {"a", "b"}).id, first.id); // a repeat
    EXPECT_TRUE(list.get(1)->needsOwner);
    EXPECT_TRUE(list.pendingAnswers("aster").empty());
    const Question answered = list.answer(1, "b");
    EXPECT_EQ(answered.answer, "b");
    EXPECT_FALSE(list.get(1)->needsOwner);
    EXPECT_THROW(list.answer(1, "again"), TaskError);
    // The answer stays for the bot until its session got it: a crash before that loses nothing.
    const auto pending = list.pendingAnswers("aster");
    ASSERT_EQ(pending.size(), 1U);
    EXPECT_EQ(pending[0].options, (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(list.pendingAnswers("aster").size(), 1U);
    list.markDelivered(pending[0].id);
    list.markDelivered(pending[0].id);
    EXPECT_TRUE(list.pendingAnswers("aster").empty());
}

TEST(Tasks, ThreeRunsWithAGoalNotMetWaitForTheOwner)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task"));
    list.setGoals(1, {"it builds", "it has a test"});
    const std::vector<Goal> bad = {{1, "", "met", ""}, {2, "", "not met", "no test"}};
    EXPECT_EQ(list.setVerdicts(1, "run-1", bad).notMetStreak, 1);
    EXPECT_EQ(list.setVerdicts(1, "run-1", bad).notMetStreak, 1); // the same run again counts once
    EXPECT_FALSE(list.setVerdicts(1, "run-2", bad).needsOwner);
    Task task = list.setVerdicts(1, "run-3", bad);
    EXPECT_EQ(task.notMetStreak, TaskList::NotMetAsk);
    EXPECT_TRUE(task.needsOwner);
    EXPECT_EQ(list.goals(1)[1].note, "no test");
    task = list.setVerdicts(1, "run-4", {{1, "", "met", ""}, {2, "", "met", ""}});
    EXPECT_EQ(task.notMetStreak, 0);
    EXPECT_FALSE(task.needsOwner);
    EXPECT_THROW(list.setVerdicts(1, "run-5", {{3, "", "met", ""}}), TaskError);
    EXPECT_THROW(list.setVerdicts(1, "run-5", {{1, "", "maybe", ""}}), TaskError);
    EXPECT_THROW(list.setVerdicts(1, "", bad), TaskError);
    // A run that was refused wrote nothing, so its name is still free.
    EXPECT_EQ(list.setVerdicts(1, "run-5", bad).notMetStreak, 1);
}

TEST(Tasks, BotsKeepTheirCooldownOverASessionStart)
{
    const TestDir dir("tasks");
    std::int64_t clock = 100;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    list.setCooldown("phee", 900, "a rate limit");
    list.registerBot({"phee", "claude-2", "claude", "worker", "worker=opus", "/state/phee", 0, {}, 0});
    const BotRow row = *list.bot("phee");
    EXPECT_EQ(row.account, "claude-2");
    EXPECT_EQ(row.cooldownUntil, 900);
    EXPECT_EQ(row.seen, 100);
    EXPECT_EQ(list.notices().front().kind, "cooldown");
    list.setCooldown("phee", 0, "");
    EXPECT_TRUE(list.notices().empty());
    EXPECT_FALSE(list.bot("nobody"));
    // A session that starts during a cooldown still shows its notice.
    list.setCooldown("phee", 900, "a rate limit");
    EXPECT_EQ(list.notices().size(), 1U);
}

TEST(Tasks, SettingsHaveDefaultsAndRules)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    EXPECT_EQ(list.setting("usage-stop"), "95");
    EXPECT_EQ(list.setting("slot-ask"), "on");
    list.setSetting("usage-stop", "80");
    EXPECT_EQ(list.setting("usage-stop"), "80");
    EXPECT_THROW(list.setSetting("usage-stop", "101"), TaskError);
    EXPECT_THROW(list.setSetting("usage-stop", "x"), TaskError);
    EXPECT_THROW(list.setSetting("slot-ask", "maybe"), TaskError);
    EXPECT_THROW(list.setSetting("color", "red"), TaskError);
    EXPECT_THROW(list.setting("color"), TaskError);
}

TEST(Tasks, ANoticeWithAKeyIsThereOnce)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.notice("slot", "slot 1 held for 16 minutes", 0, "nocti", "slot:1");
    list.notice("slot", "slot 1 held for 17 minutes", 0, "nocti", "slot:1");
    list.notice("route", "no bot is free");
    list.notice("route", "no bot is free");
    EXPECT_EQ(list.notices().size(), 3U);
    list.closeNotice("slot:1");
    EXPECT_EQ(list.notices().size(), 2U);
}

TEST(Tasks, AFileOfAnotherFormatIsRefused)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    {
        TaskList list(path);
    }
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(path.c_str(), &db), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(db, "PRAGMA user_version = 99", nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(db);
    EXPECT_THROW(TaskList again(path), TaskError);
    // The file is as it was: a nocti of another version can still read it.
    ASSERT_EQ(sqlite3_open(path.c_str(), &db), SQLITE_OK);
    sqlite3_stmt* read = nullptr;
    ASSERT_EQ(sqlite3_prepare_v2(db, "SELECT count(*) FROM tasks", -1, &read, nullptr), SQLITE_OK);
    EXPECT_EQ(sqlite3_step(read), SQLITE_ROW);
    sqlite3_finalize(read);
    sqlite3_close(db);
}
