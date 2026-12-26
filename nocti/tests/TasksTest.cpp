// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Tasks.h"

#include "TestDir.h"

#include <gtest/gtest.h>

#include <cstddef>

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

TEST(Tasks, AnAnswerIsSafeToRepeatAndSaysWhenItsQuestionIsGone)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task"));
    list.add(request("another task"));
    // A task with no question: nothing changes, and it is no error.
    AnswerOutcome outcome = list.answerQuestion(1, "x");
    EXPECT_EQ(outcome.result, "gone");
    EXPECT_EQ(outcome.reason, "T-1 has no open question: nothing changed");
    EXPECT_FALSE(outcome.question);
    list.claim(1, "aster", "agy");
    const Question first = list.ask(1, "aster", "Which base?", {"main", "v3.6"});
    const Question second = list.ask(1, "aster", "Which name?", {});
    const std::size_t events = list.events(1).size();
    // Two open questions: an answer with no number would, at its repeat, answer the second one.
    EXPECT_THROW(list.answerQuestion(1, "main"), TaskError);
    EXPECT_TRUE(list.pendingAnswers("aster").empty());

    outcome = list.answerQuestion(1, "main", first.id);
    EXPECT_EQ(outcome.result, "answered");
    ASSERT_TRUE(outcome.question);
    EXPECT_EQ(outcome.question->answer, "main");
    EXPECT_TRUE(list.get(1)->needsOwner) << "the second question is open";
    // The same answer from a second window: a repeat, with no second line of the event log.
    outcome = list.answerQuestion(1, "main", first.id);
    EXPECT_EQ(outcome.result, "repeat");
    EXPECT_EQ(outcome.reason, "T-1 has this answer already: nothing changed");
    ASSERT_TRUE(outcome.question);
    EXPECT_EQ(outcome.question->id, first.id);
    // Another answer for the question that has one changes nothing, and does not answer the next question.
    outcome = list.answerQuestion(1, "v3.6", first.id);
    EXPECT_EQ(outcome.result, "gone");
    EXPECT_EQ(list.questions(1)[0].answer, "main");
    EXPECT_FALSE(list.questions(1)[1].answer);
    EXPECT_EQ(list.events(1).size(), events + 1);
    EXPECT_EQ(list.pendingAnswers("aster").size(), 1U);

    // With no number, the answer is for the one open question, and a repeat of it is a repeat.
    EXPECT_EQ(list.answerQuestion(1, "panel").result, "answered");
    EXPECT_EQ(list.answerQuestion(1, "panel").result, "repeat");
    EXPECT_EQ(list.answerQuestion(1, "other").result, "gone");
    EXPECT_FALSE(list.get(1)->needsOwner);
    EXPECT_EQ(list.questions(1)[1].id, second.id);
    EXPECT_EQ(list.questions(1)[1].answer, "panel");

    // The question of a task that ended is gone. A question of another task, and a task that is not in the
    // list, are errors of the caller.
    const Question last = list.ask(1, "aster", "One more?", {});
    list.cancel(1);
    outcome = list.answerQuestion(1, "yes", last.id);
    EXPECT_EQ(outcome.result, "gone");
    EXPECT_EQ(outcome.reason, "T-1 is failed: nothing changed");
    EXPECT_FALSE(list.questions(1)[2].answer);
    EXPECT_TRUE(list.openQuestions().empty());
    EXPECT_THROW(list.answerQuestion(2, "x", first.id), TaskError);
    EXPECT_THROW(list.answerQuestion(9, "x"), TaskError);
}

TEST(Tasks, TheBotThatHasTheTaskNowGetsTheAnswer)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.add(request("a task"));
    list.claim(1, "aster", "agy");
    list.ask(1, "aster", "Which base?", {});
    // The owner gives the task to another bot, and then answers.
    list.give(1, "phee");
    EXPECT_EQ(list.answerQuestion(1, "main").result, "answered");
    EXPECT_TRUE(list.pendingAnswers("aster").empty());
    EXPECT_TRUE(list.pendingAnswers("phee").empty()) << "phee did not claim the task yet";
    EXPECT_TRUE(list.pendingAnswers("").empty());
    list.claim(1, "phee", "claude-2");
    ASSERT_EQ(list.pendingAnswers("phee").size(), 1U);
    EXPECT_EQ(list.pendingAnswers("phee")[0].answer, "main");
}

TEST(Tasks, AnOldRecordOfTheAskHookDoesNotHideANewOne)
{
    const TestDir dir("tasks");
    std::int64_t clock = 1000;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag", "call-1"));
    // The session ended with no sign, and comes back after a day with the same call.
    clock += TaskList::AskMaxAge + 1;
    EXPECT_TRUE(list.asks().empty());
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag", "call-1"));
    EXPECT_EQ(list.asks().size(), 1U);
}

TEST(Tasks, TheRecordsOfTheAskHookCloseWhenTheSessionGoesOn)
{
    const TestDir dir("tasks");
    std::int64_t clock = 1000;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    EXPECT_TRUE(list.asks().empty());
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag"));
    EXPECT_FALSE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag")); // a repeat
    EXPECT_TRUE(list.recordAsk("phee", "s2", "/w", "gh release create v1", "a release"));
    ASSERT_EQ(list.asks().size(), 2U);
    EXPECT_EQ(list.asks()[0].reason, "a tag");
    EXPECT_EQ(list.asks()[0].command, "git tag v1");
    EXPECT_EQ(list.asks()[0].created, 1000);
    // The next call of a session that asks takes the place of its record: a session of a client that gives no id waits
    // at one call.
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git push --force", "a forced push"));
    ASSERT_EQ(list.asks().size(), 2U);
    EXPECT_EQ(list.asks()[1].reason, "a forced push");
    EXPECT_EQ(list.settleAsks("s1"), 1);
    EXPECT_EQ(list.settleAsks("s1"), 0);
    ASSERT_EQ(list.asks().size(), 1U);
    EXPECT_EQ(list.asks()[0].bot, "phee");
    // A record of a session that ended with no sign says nothing after a day.
    clock += TaskList::AskMaxAge + 1;
    EXPECT_TRUE(list.asks().empty());
    EXPECT_THROW(list.recordAsk("nocti", "s1", "/w", "x", ""), TaskError);
}

TEST(Tasks, ASessionWaitsAtMoreThanOneCallWhenTheCallsHaveIds)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    // Two calls side by side, or a call of the session and one of its subagent: both wait.
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag", "call-1"));
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "gh release create v1", "a release", "call-2"));
    EXPECT_FALSE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag", "call-1")); // a repeat
    ASSERT_EQ(list.asks().size(), 2U);
    EXPECT_EQ(list.asks()[0].call, "call-1");
    // A call that ran closes its own record only, and a call that the list does not have closes nothing.
    EXPECT_EQ(list.settleAsks("s1", "call-9"), 0);
    EXPECT_EQ(list.settleAsks("s1", "call-1"), 1);
    EXPECT_EQ(list.settleAsks("s1", "call-1"), 0);
    ASSERT_EQ(list.asks().size(), 1U);
    EXPECT_EQ(list.asks()[0].call, "call-2");
    EXPECT_EQ(list.settleAsks("other", "call-2"), 0);
    // The end of the turn closes what is left.
    EXPECT_EQ(list.settleAsks("s1"), 1);
    EXPECT_TRUE(list.asks().empty());
}

TEST(Tasks, NoticesOfAKindCloseExceptTheKeysToKeep)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    list.notice("slot", "one", 0, {}, "slot:1:1:1");
    list.notice("slot", "two", 0, {}, "slot:2:2:2");
    list.notice("route", "other", 0, {}, "model-down");
    EXPECT_EQ(list.closeNotices("slot", {"slot:2:2:2"}), 1);
    EXPECT_EQ(list.closeNotices("slot", {"slot:2:2:2"}), 0);
    const auto left = list.notices();
    ASSERT_EQ(left.size(), 2U);
    EXPECT_EQ(left[0].key, "model-down");
    EXPECT_EQ(left[1].key, "slot:2:2:2");
}

namespace {

/// The tables of the format 1, as phosphor-bots#5 merged them.
constexpr const char* FormatOne = R"sql(
CREATE TABLE tasks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    request TEXT NOT NULL,
    directory TEXT NOT NULL DEFAULT '',
    state TEXT NOT NULL DEFAULT 'open'
        CHECK (state IN ('open', 'claimed', 'working', 'review', 'done', 'failed')),
    bot TEXT NOT NULL DEFAULT '',
    account TEXT NOT NULL DEFAULT '',
    size TEXT NOT NULL DEFAULT '' CHECK (size IN ('', 'small', 'big')),
    route_step TEXT NOT NULL DEFAULT '',
    route_probability REAL,
    source TEXT NOT NULL DEFAULT '',
    origin TEXT NOT NULL DEFAULT '',
    prs TEXT NOT NULL DEFAULT '[]',
    progress TEXT NOT NULL DEFAULT '',
    reason TEXT NOT NULL DEFAULT '',
    verify INTEGER NOT NULL DEFAULT 0,
    not_met_streak INTEGER NOT NULL DEFAULT 0,
    verify_run TEXT NOT NULL DEFAULT '',
    needs_owner INTEGER NOT NULL DEFAULT 0,
    created INTEGER NOT NULL,
    updated INTEGER NOT NULL,
    claimed INTEGER NOT NULL DEFAULT 0,
    finished INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX tasks_state ON tasks (state);
CREATE TABLE bots (
    bot TEXT PRIMARY KEY,
    account TEXT NOT NULL DEFAULT '',
    agent TEXT NOT NULL DEFAULT '',
    roles TEXT NOT NULL DEFAULT '',
    models TEXT NOT NULL DEFAULT '',
    state_dir TEXT NOT NULL DEFAULT '',
    cooldown_until INTEGER NOT NULL DEFAULT 0,
    cooldown_reason TEXT NOT NULL DEFAULT '',
    seen INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE questions (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    task INTEGER NOT NULL REFERENCES tasks (id),
    bot TEXT NOT NULL DEFAULT '',
    question TEXT NOT NULL,
    options TEXT NOT NULL DEFAULT '[]',
    answer TEXT,
    asked INTEGER NOT NULL,
    answered INTEGER NOT NULL DEFAULT 0,
    delivered INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE goals (
    task INTEGER NOT NULL REFERENCES tasks (id),
    position INTEGER NOT NULL,
    text TEXT NOT NULL,
    verdict TEXT NOT NULL DEFAULT '' CHECK (verdict IN ('', 'met', 'not met')),
    note TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (task, position)
);
CREATE TABLE reports (
    task INTEGER PRIMARY KEY REFERENCES tasks (id),
    text TEXT NOT NULL,
    bot TEXT NOT NULL DEFAULT '',
    updated INTEGER NOT NULL
);
CREATE TABLE notices (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    kind TEXT NOT NULL,
    text TEXT NOT NULL,
    task INTEGER NOT NULL DEFAULT 0,
    bot TEXT NOT NULL DEFAULT '',
    key TEXT NOT NULL DEFAULT '',
    closed INTEGER NOT NULL DEFAULT 0,
    created INTEGER NOT NULL
);
CREATE TABLE settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    at INTEGER NOT NULL,
    task INTEGER NOT NULL DEFAULT 0,
    bot TEXT NOT NULL DEFAULT '',
    kind TEXT NOT NULL,
    detail TEXT NOT NULL DEFAULT ''
);
CREATE INDEX events_task ON events (task);
INSERT INTO tasks (request, state, bot, created, updated) VALUES ('a task of the old format', 'claimed', 'aster', 10, 10);
INSERT INTO questions (task, bot, question, asked) VALUES (1, 'aster', 'Which base?', 11);
INSERT INTO notices (kind, text, key, created) VALUES ('route', 'the model of the route gives no answer', 'model-down', 12);
INSERT INTO settings (key, value) VALUES ('slot-ask', 'off');
PRAGMA user_version = 1;
)sql";

void runSql(const std::string& path, const char* sql)
{
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(path.c_str(), &db), SQLITE_OK);
    char* message = nullptr;
    EXPECT_EQ(sqlite3_exec(db, sql, nullptr, nullptr, &message), SQLITE_OK) << (message ? message : "");
    sqlite3_free(message);
    sqlite3_close(db);
}

int formatOf(const std::string& path)
{
    sqlite3* db = nullptr;
    sqlite3_open(path.c_str(), &db);
    sqlite3_stmt* statement = nullptr;
    sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &statement, nullptr);
    const int version = sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int(statement, 0) : -1;
    sqlite3_finalize(statement);
    sqlite3_close(db);
    return version;
}

} // namespace

TEST(Tasks, AListOfTheFormat1GetsTheNewTablesAndKeepsItsRows)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    runSql(path, FormatOne);
    ASSERT_EQ(formatOf(path), 1);
    {
        TaskList list(path);
        EXPECT_EQ(list.get(1)->request, "a task of the old format");
        EXPECT_EQ(list.setting("slot-ask"), "off");
        ASSERT_EQ(list.notices().size(), 1U);
        EXPECT_EQ(list.notices()[0].key, "model-down");
        ASSERT_EQ(list.openQuestions().size(), 1U);
        // What the new format adds works on the old rows.
        EXPECT_TRUE(list.recordAsk("aster", "s1", "/w", "git tag v1", "a tag"));
        EXPECT_EQ(list.answerQuestion(1, "main").result, "answered");
    }
    const int current = formatOf(path);
    EXPECT_GT(current, 1);
    // The steps are safe to repeat: a file that kept the old number (a crash between the step and the number
    // cannot happen in one transaction, but a copy of an old header can) runs them again and loses nothing.
    runSql(path, "PRAGMA user_version = 1");
    {
        TaskList list(path);
        EXPECT_EQ(list.asks().size(), 1U);
        EXPECT_EQ(list.questions(1)[0].answer, "main");
    }
    EXPECT_EQ(formatOf(path), current);
    // A second open of the current format changes nothing.
    {
        TaskList list(path);
        EXPECT_EQ(list.asks().size(), 1U);
    }
    // A file of a newer format is refused, and stays as it is.
    runSql(path, "PRAGMA user_version = 999");
    EXPECT_THROW(TaskList{path}, TaskError);
    EXPECT_EQ(formatOf(path), 999);
}

namespace {

/// What the format 2 added to the format 1, as phosphor-bots#7 merged it, with rows of that format.
constexpr const char* FormatTwoMore = R"sql(
CREATE TABLE asks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    bot TEXT NOT NULL DEFAULT '',
    session TEXT NOT NULL DEFAULT '',
    directory TEXT NOT NULL DEFAULT '',
    command TEXT NOT NULL DEFAULT '',
    reason TEXT NOT NULL,
    call TEXT NOT NULL DEFAULT '',
    created INTEGER NOT NULL,
    closed INTEGER NOT NULL DEFAULT 0
);
INSERT INTO bots (bot, account, agent, state_dir, seen) VALUES ('aster', 'agy', 'agy', '/state/aster', 5);
INSERT INTO goals (task, position, text, verdict, note) VALUES (1, 1, 'it builds', 'not met', 'a warning');
INSERT INTO reports (task, text, bot, updated) VALUES (1, 'the report', 'aster', 20);
UPDATE tasks SET verify = 1, not_met_streak = 2, verify_run = 'run-2' WHERE id = 1;
PRAGMA user_version = 2;
)sql";

} // namespace

TEST(Tasks, AListOfTheFormat2GetsTheVerifierColumnsAndKeepsItsRows)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    runSql(path, FormatOne);
    runSql(path, FormatTwoMore);
    ASSERT_EQ(formatOf(path), 2);
    {
        TaskList list(path, [] {
            return 100;
        });
        const Task task = *list.get(1);
        EXPECT_EQ(task.request, "a task of the old format");
        EXPECT_TRUE(task.verify);
        EXPECT_EQ(task.notMetStreak, 2);
        EXPECT_EQ(task.verifyRun, "run-2");
        // A run of the old format has no result to tell, and its state is not known.
        EXPECT_EQ(task.verifyState, "");
        EXPECT_TRUE(list.pendingVerdicts("aster").empty());
        EXPECT_EQ(list.goals(1)[0].note, "a warning");
        EXPECT_EQ(list.report(1)->text, "the report");
        ASSERT_TRUE(list.bot("aster"));
        EXPECT_EQ(list.bot("aster")->configDir, "");
        EXPECT_EQ(list.bot("aster")->stateDir, "/state/aster");
        // What the new format adds works on the old rows: the third run in a row waits for the owner.
        const Task after = list.setVerdicts(1, "run-3", {{1, "", "not met", "still a warning"}}, "phee");
        EXPECT_EQ(after.notMetStreak, 3);
        EXPECT_TRUE(after.needsOwner);
        EXPECT_EQ(after.verifyState, "not met");
        EXPECT_EQ(after.verifyBot, "phee");
        EXPECT_EQ(after.verifyAt, 100);
        list.registerBot({"phee", "claude-2", "claude", "", "", "", 0, {}, 0, "/home/owner/.claude-phee"});
        EXPECT_EQ(list.bot("phee")->configDir, "/home/owner/.claude-phee");
    }
    const int current = formatOf(path);
    EXPECT_EQ(current, 7);
    // The step is safe to repeat: with the old number, the columns that are there stay, with their values.
    runSql(path, "PRAGMA user_version = 2");
    {
        TaskList list(path);
        EXPECT_EQ(list.get(1)->verifyState, "not met");
        EXPECT_EQ(list.bot("phee")->configDir, "/home/owner/.claude-phee");
    }
    EXPECT_EQ(formatOf(path), current);
    // From the format 1 in one open, too.
    const std::string old = dir.file("old.db");
    runSql(old, FormatOne);
    {
        TaskList list(old);
        EXPECT_EQ(list.get(1)->verifyState, "");
        EXPECT_TRUE(list.asks().empty());
    }
    EXPECT_EQ(formatOf(old), current);
}

namespace {

/// What the format 3 added to the format 2, as phosphor-bots#9 merged it, with a row of that format.
constexpr const char* FormatThreeMore = R"sql(
ALTER TABLE tasks ADD COLUMN verify_state TEXT NOT NULL DEFAULT '';
ALTER TABLE tasks ADD COLUMN verify_reason TEXT NOT NULL DEFAULT '';
ALTER TABLE tasks ADD COLUMN verify_bot TEXT NOT NULL DEFAULT '';
ALTER TABLE tasks ADD COLUMN verify_at INTEGER NOT NULL DEFAULT 0;
ALTER TABLE tasks ADD COLUMN verify_told INTEGER NOT NULL DEFAULT 1;
ALTER TABLE tasks ADD COLUMN verify_report INTEGER NOT NULL DEFAULT 0;
ALTER TABLE bots ADD COLUMN config_dir TEXT NOT NULL DEFAULT '';
INSERT INTO asks (bot, session, directory, command, reason, call, created)
    VALUES ('aster', 's1', '/w', 'git tag v1', 'a tag', 'call-1', strftime('%s', 'now'));
UPDATE tasks SET verify_state = 'not met', verify_bot = 'phee' WHERE id = 1;
PRAGMA user_version = 3;
)sql";

} // namespace

TEST(Tasks, AListOfTheFormat3GetsTheAgentOfACallAndKeepsItsRows)
{
    const TestDir dir("tasks");
    const std::string path = dir.file("tasks.db");
    runSql(path, FormatOne);
    runSql(path, FormatTwoMore);
    runSql(path, FormatThreeMore);
    ASSERT_EQ(formatOf(path), 3);
    {
        TaskList list(path);
        EXPECT_EQ(list.get(1)->verifyState, "not met");
        EXPECT_EQ(list.get(1)->verifyBot, "phee");
        // The record of the old format is of the main agent, and the end of the main turn closes it.
        ASSERT_EQ(list.asks().size(), 1U);
        EXPECT_EQ(list.asks()[0].call, "call-1");
        EXPECT_EQ(list.asks()[0].agent, "");
        EXPECT_TRUE(list.recordAsk("aster", "s1", "/w", "gh release create v1", "a release", "call-2", "agent-a"));
        EXPECT_EQ(list.settleAgentAsks("s1", ""), 1);
        ASSERT_EQ(list.asks().size(), 1U);
        EXPECT_EQ(list.asks()[0].agent, "agent-a");
    }
    const int current = formatOf(path);
    EXPECT_EQ(current, 7);
    // The step is safe to repeat.
    runSql(path, "PRAGMA user_version = 3");
    {
        TaskList list(path);
        ASSERT_EQ(list.asks().size(), 1U);
        EXPECT_EQ(list.asks()[0].agent, "agent-a");
    }
    EXPECT_EQ(formatOf(path), current);
    // From the format 1 in one open, too.
    const std::string old = dir.file("old.db");
    runSql(old, FormatOne);
    {
        TaskList list(old);
        EXPECT_TRUE(list.recordAsk("aster", "s1", "/w", "git tag v1", "a tag", "call-1", "agent-a"));
    }
    EXPECT_EQ(formatOf(old), current);
}

TEST(Tasks, TheEndOfATurnClosesTheRecordsOfItsAgentOnly)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v1", "a tag", "call-1"));
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v2", "a tag", "call-2", "agent-a"));
    EXPECT_TRUE(list.recordAsk("nocti", "s1", "/w", "git tag v3", "a tag", "call-3", "agent-b"));
    EXPECT_TRUE(list.recordAsk("nocti", "s2", "/w", "git tag v4", "a tag", "call-4", "agent-a"));
    EXPECT_EQ(list.settleAgentAsks("s1", "agent-a"), 1);
    EXPECT_EQ(list.settleAgentAsks("s1", "agent-a"), 0);
    EXPECT_EQ(list.settleAgentAsks("s1", ""), 1);
    ASSERT_EQ(list.asks().size(), 2U);
    EXPECT_EQ(list.asks()[0].agent, "agent-b");
    EXPECT_EQ(list.asks()[1].session, "s2");
    // A client that gives no id of a call: the next call of an agent takes the place of its own record only.
    EXPECT_TRUE(list.recordAsk("nocti", "s3", "/w", "git tag v5", "a tag"));
    EXPECT_TRUE(list.recordAsk("nocti", "s3", "/w", "git tag v6", "a tag", "", "agent-a"));
    EXPECT_TRUE(list.recordAsk("nocti", "s3", "/w", "git tag v7", "a tag"));
    std::vector<std::string> commands;
    for (const auto& ask : list.asks())
        if (ask.session == "s3")
            commands.push_back(ask.command);
    EXPECT_EQ(commands, (std::vector<std::string>{"git tag v6", "git tag v7"}));
    // The same command of another agent is another record, not a repeat.
    EXPECT_TRUE(list.recordAsk("nocti", "s3", "/w", "git tag v7", "a tag", "", "agent-b"));
    EXPECT_FALSE(list.recordAsk("nocti", "s3", "/w", "git tag v7", "a tag", "", "agent-b"));
    // The end of the session closes all of it.
    EXPECT_EQ(list.settleAsks("s3"), 3);
}

TEST(Tasks, AFailedCheckIsNoVerdictAndTheBotHearsOfEachRunOnce)
{
    const TestDir dir("tasks");
    std::int64_t clock = 50;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    NewTask opted = request("a task");
    opted.verify = true;
    list.add(opted);
    list.claim(1, "nocti", "claude-1");
    // Not due: no goals, then no report.
    EXPECT_TRUE(list.verifyDue("nocti").empty());
    list.setGoals(1, {"it builds", "it has a test"});
    EXPECT_TRUE(list.verifyDue("nocti").empty());
    list.setReport(1, "nocti", "done");
    ASSERT_EQ(list.verifyDue("nocti").size(), 1U);
    EXPECT_TRUE(list.verifyDue("phee").empty());
    EXPECT_TRUE(list.verifyDue("").empty());
    const std::string run = TaskList::runOf(*list.report(1));
    EXPECT_EQ(run, "report-50");

    // A failed check: no goal has a verdict, the count of the runs in a row stays, and the report is checked.
    // What the run read: these goals, and this report.
    RunBasis basis{{"it builds", "it has a test"}, list.report(1)->updated};
    Task task = list.failVerification(1, run, "the verifier ended with the exit status 1", "phee", &basis);
    EXPECT_EQ(task.verifyState, "failed");
    EXPECT_EQ(task.verifyReason, "the verifier ended with the exit status 1");
    EXPECT_EQ(task.verifyBot, "phee");
    EXPECT_EQ(task.notMetStreak, 0);
    EXPECT_FALSE(task.needsOwner);
    EXPECT_EQ(list.goals(1)[0].verdict, "");
    EXPECT_TRUE(list.verifyDue("nocti").empty());
    const std::size_t events = list.events(1).size();
    list.failVerification(1, run, "another reason", "phee"); // a repeat
    EXPECT_EQ(list.get(1)->verifyReason, "the verifier ended with the exit status 1");
    EXPECT_EQ(list.events(1).size(), events);
    EXPECT_THROW(list.failVerification(1, "", "x"), TaskError);

    // The bot hears of the run once. A newer run stays to be told.
    ASSERT_EQ(list.pendingVerdicts("nocti").size(), 1U);
    EXPECT_TRUE(list.pendingVerdicts("phee").empty());
    list.setVerdicts(1, "run-b", {{1, "", "met", ""}, {2, "", "not met", "no test"}}, "phee");
    list.markVerdictTold(1, run);
    ASSERT_EQ(list.pendingVerdicts("nocti").size(), 1U) << "the told run is not the last one";
    list.markVerdictTold(1, "run-b");
    list.markVerdictTold(1, "run-b");
    EXPECT_TRUE(list.pendingVerdicts("nocti").empty());

    // The same report text again is not due. A new text is, and so is the old report after new goals.
    clock = 60;
    list.setReport(1, "nocti", "done");
    EXPECT_TRUE(list.verifyDue("nocti").empty());
    list.setReport(1, "nocti", "done, with the test");
    EXPECT_EQ(list.verifyDue("nocti").size(), 1U);
    // A new text in the same second is newer too: a run that read the text before it does not count for it.
    const std::int64_t written = list.report(1)->updated;
    list.setReport(1, "nocti", "done, with the test and the docs");
    EXPECT_GT(list.report(1)->updated, written);
    basis.reportAt = list.report(1)->updated;
    list.setVerdicts(1, TaskList::runOf(*list.report(1)), {{1, "", "met", ""}, {2, "", "met", ""}}, "phee", &basis);
    EXPECT_TRUE(list.verifyDue("nocti").empty());
    // A run that read other goals writes nothing.
    const RunBasis other{{"it builds"}, basis.reportAt};
    EXPECT_NE(list.setVerdicts(1, "run-x", {{1, "", "not met", ""}}, "phee", &other).verifyRun, "run-x");
    EXPECT_NE(list.failVerification(1, "run-y", "x", "phee", &other).verifyRun, "run-y");
    EXPECT_EQ(list.get(1)->verifyState, "met");
    list.setGoals(1, {"it builds", "it has a test", "the docs name it"});
    EXPECT_EQ(list.verifyDue("nocti").size(), 1U);
    // A task that ended as failed, and a task that left the verifier, are not checked.
    list.setVerify(1, false);
    EXPECT_TRUE(list.verifyDue("nocti").empty());
    list.setVerify(1, true);
    list.finish(1, "nocti", "done");
    EXPECT_EQ(list.verifyDue("nocti").size(), 1U) << "a task that is done is still checked";
}

TEST(Tasks, NewGoalsAndLeavingTheVerifierEndTheWaitForTheOwner)
{
    const TestDir dir("tasks");
    TaskList list(dir.file("tasks.db"));
    NewTask opted = request("a task");
    opted.verify = true;
    list.add(opted);
    list.claim(1, "nocti", "claude-1");
    list.setGoals(1, {"it builds"});
    const std::vector<Goal> bad = {{1, "", "not met", "a warning"}};
    list.setVerdicts(1, "run-1", bad);
    list.setVerdicts(1, "run-2", bad);
    EXPECT_TRUE(list.setVerdicts(1, "run-3", bad).needsOwner);
    // A task that failed does not wait for the owner because of a run that ends after it.
    {
        NewTask second = request("a second task");
        second.verify = true;
        list.add(second);
        list.claim(2, "phee", "claude-2");
        list.setGoals(2, {"it builds"});
        list.setVerdicts(2, "run-1", bad);
        list.setVerdicts(2, "run-2", bad);
        list.finish(2, "phee", "failed", "no time");
        const Task ended = list.setVerdicts(2, "run-3", bad);
        EXPECT_EQ(ended.notMetStreak, 3);
        EXPECT_FALSE(ended.needsOwner);
        EXPECT_TRUE(list.notMetTasks().size() == 1U && list.notMetTasks()[0].id == 1);
    }
    // The task leaves the verifier: it does not wait because of it. It can opt in again.
    Task task = list.setVerify(1, false);
    EXPECT_FALSE(task.verify);
    EXPECT_FALSE(task.needsOwner);
    EXPECT_EQ(task.notMetStreak, 0);
    const std::size_t events = list.events(1).size();
    list.setVerify(1, false); // a repeat
    EXPECT_EQ(list.events(1).size(), events);
    EXPECT_TRUE(list.setVerify(1, true).verify);
    list.setVerdicts(1, "run-4", bad);
    list.setVerdicts(1, "run-5", bad);
    EXPECT_TRUE(list.setVerdicts(1, "run-6", bad).needsOwner);
    // New goals have no verdict and no run. An open question still waits.
    list.ask(1, "nocti", "Which one?", {});
    list.setGoals(1, {"it builds", "it has a test"});
    task = *list.get(1);
    EXPECT_EQ(task.notMetStreak, 0);
    EXPECT_EQ(task.verifyState, "");
    EXPECT_EQ(task.verifyRun, "");
    EXPECT_TRUE(task.needsOwner);
    EXPECT_TRUE(list.pendingVerdicts("nocti").empty());
    list.answerQuestion(1, "this one");
    EXPECT_FALSE(list.get(1)->needsOwner);
    EXPECT_THROW(list.setVerify(9, true), TaskError);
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
    list.registerBot({"phee", "claude-2", "claude", "worker", "worker=opus", "/state/phee", 0, {}, 0, {}});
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

TEST(Tasks, EvidenceAfterTheErrorEndsACooldown)
{
    const TestDir dir("tasks");
    std::int64_t clock = 1000;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    EXPECT_FALSE(list.endCooldown("phee", clock, "x")) << "no such bot";
    list.setCooldown("phee", 500000, "a rate limit");
    // A call from before the error, and one of an answer that was in flight.
    clock = 1000 + 2 * TaskList::CooldownSettle;
    EXPECT_FALSE(list.endCooldown("phee", 990, "x"));
    EXPECT_FALSE(list.endCooldown("phee", 1000 + TaskList::CooldownSettle - 1, "x"));
    EXPECT_EQ(list.bot("phee")->cooldownUntil, 500000);
    // A second error with the same end starts the time again.
    list.setCooldown("phee", 500000, "a rate limit");
    EXPECT_EQ(list.notices().size(), 1U);
    const std::int64_t second = clock;
    clock += TaskList::CooldownSettle;
    EXPECT_FALSE(list.endCooldown("phee", second + TaskList::CooldownSettle - 1, "x"));
    EXPECT_TRUE(list.endCooldown("phee", second + TaskList::CooldownSettle, "x"));
    EXPECT_EQ(list.bot("phee")->cooldownUntil, 0);
    EXPECT_EQ(list.bot("phee")->cooldownReason, "");
    EXPECT_TRUE(list.notices().empty());
    EXPECT_FALSE(list.endCooldown("phee", clock, "x")) << "it ended already";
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

TEST(Tasks, SchemaV5DispatchLeaseAndSettingsWorkAtomically)
{
    const TestDir dir("tasks-v5");
    std::int64_t clock = 5000;
    TaskList list(dir.file("tasks.db"), [&clock] {
        return clock;
    });

    EXPECT_TRUE(list.autoSpawn());
    EXPECT_EQ(list.maxWorkers(), 2);
    list.setSetting("auto-spawn", "off");
    EXPECT_FALSE(list.autoSpawn());
    list.setSetting("max-workers", "4");
    EXPECT_EQ(list.maxWorkers(), 4);
    EXPECT_THROW(list.setSetting("max-workers", "0"), TaskError);
    EXPECT_THROW(list.setSetting("max-workers", "9"), TaskError);
    EXPECT_THROW(list.setSetting("auto-spawn", "maybe"), TaskError);

    NewTask nt;
    nt.request = "build example-app";
    nt.directory = "/tmp/example-org/example-app";
    nt.umbrella = "example-org";
    nt.source = "cli";
    const Task t = list.add(nt);
    EXPECT_EQ(t.umbrella, "example-org");
    EXPECT_EQ(t.spawnState, "");
    EXPECT_EQ(t.workerPane, 0);

    // First lease succeeds; immediate second lease fails until lease expires.
    EXPECT_TRUE(list.leaseForDispatch(t.id, "aster", "example-org", nt.directory, 60));
    EXPECT_FALSE(list.leaseForDispatch(t.id, "nocti", "example-org", nt.directory, 60));
    const Task leased = *list.get(t.id);
    EXPECT_EQ(leased.spawnState, "spawning");
    EXPECT_EQ(leased.spawnAttempts, 1);

    // Recording worker pane transitions to running.
    const Task running = list.recordWorker(t.id, 42, "sess-1", "running");
    EXPECT_EQ(running.workerPane, 42);
    EXPECT_EQ(running.workerSession, "sess-1");
    EXPECT_EQ(running.spawnState, "running");

    // Stale spawning lease on another task can be re-leased after leaseSeconds (even by another bot when non-owner).
    const Task t2 = list.add(nt);
    EXPECT_TRUE(list.leaseForDispatch(t2.id, "aster", "example-org", nt.directory, 60));
    clock += 61;
    EXPECT_TRUE(list.leaseForDispatch(t2.id, "nocti", "example-org", nt.directory, 60));
    EXPECT_EQ(list.get(t2.id)->spawnAttempts, 2);
    EXPECT_EQ(list.get(t2.id)->bot, "nocti");

    // recordWorker validates spawnState, clears pane on exited, and is idempotent.
    EXPECT_THROW(list.recordWorker(t2.id, 50, "", "bogus"), TaskError);
    const std::size_t beforeEvents = list.events(t2.id).size();
    list.recordWorker(t2.id, 50, "s2", "running");
    EXPECT_EQ(list.events(t2.id).size(), beforeEvents + 1);
    list.recordWorker(t2.id, 50, "s2", "running");
    EXPECT_EQ(list.events(t2.id).size(), beforeEvents + 1);
    const Task exited = list.recordWorker(t2.id, 0, "", "exited");
    EXPECT_EQ(exited.workerPane, 0);
    EXPECT_TRUE(exited.workerSession.empty());

    // give() resets stale worker/spawn state.
    const Task given = list.give(t.id, "phee");
    EXPECT_EQ(given.spawnState, "");
    EXPECT_EQ(given.workerPane, 0);
    EXPECT_EQ(given.spawnAttempts, 0);

    // Finished tasks refuse recordWorker.
    list.cancel(t2.id);
    EXPECT_THROW(list.recordWorker(t2.id, 99, "", "running"), TaskError);
}

TEST(Tasks, LeaseForDispatchEnforcesMaxWorkersAtomicallyAcrossConnections)
{
    const TestDir dir("tasks-max-workers-race");
    const std::string db = dir.file("tasks.db");
    std::int64_t clock = 7000;
    TaskList a(db, [&clock] {
        return clock;
    });
    TaskList b(db, [&clock] {
        return clock;
    });
    a.setSetting("max-workers", "1");
    const Task t1 = a.add({"task 1", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task t2 = a.add({"task 2", "/tmp/d", "", "", "", {}, "cli", "", false});

    EXPECT_TRUE(a.leaseForDispatch(t1.id, "nocti", "pw", "/tmp/d", 60));
    // Second connection sees the active lease inside BEGIN IMMEDIATE and enforces max-workers=1.
    EXPECT_FALSE(b.leaseForDispatch(t2.id, "aster", "pw", "/tmp/d", 60));
}

TEST(Tasks, MigratesSchemaV4ToV5PreservingRows)
{
    const TestDir dir("tasks-v4-migrate");
    const std::string path = dir.file("tasks.db");
    // Create a minimal v4 schema database directly with sqlite3.
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(path.c_str(), &db), SQLITE_OK);
    const char* v4Sql = R"sql(
        PRAGMA user_version = 4;
        CREATE TABLE tasks (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            request TEXT NOT NULL,
            directory TEXT NOT NULL DEFAULT '',
            size TEXT NOT NULL DEFAULT '',
            route_step TEXT NOT NULL DEFAULT '',
            route_probability REAL,
            state TEXT NOT NULL DEFAULT 'open',
            bot TEXT NOT NULL DEFAULT '',
            account TEXT NOT NULL DEFAULT '',
            progress TEXT NOT NULL DEFAULT '',
            reason TEXT NOT NULL DEFAULT '',
            prs TEXT NOT NULL DEFAULT '[]',
            source TEXT NOT NULL DEFAULT '',
            origin TEXT NOT NULL DEFAULT '',
            needs_owner INTEGER NOT NULL DEFAULT 0,
            verify INTEGER NOT NULL DEFAULT 0,
            not_met_streak INTEGER NOT NULL DEFAULT 0,
            verify_run TEXT NOT NULL DEFAULT '',
            verify_state TEXT NOT NULL DEFAULT '',
            verify_reason TEXT NOT NULL DEFAULT '',
            verify_bot TEXT NOT NULL DEFAULT '',
            verify_at INTEGER NOT NULL DEFAULT 0,
            verify_told INTEGER NOT NULL DEFAULT 1,
            verify_report INTEGER NOT NULL DEFAULT 0,
            created INTEGER NOT NULL,
            claimed INTEGER NOT NULL DEFAULT 0,
            updated INTEGER NOT NULL,
            finished INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE bots (bot TEXT PRIMARY KEY, account TEXT NOT NULL DEFAULT '', agent TEXT NOT NULL DEFAULT '',
            roles TEXT NOT NULL DEFAULT '', models TEXT NOT NULL DEFAULT '', state_dir TEXT NOT NULL DEFAULT '',
            pid INTEGER NOT NULL DEFAULT 0, updated INTEGER NOT NULL DEFAULT 0, cooldown_until INTEGER NOT NULL DEFAULT 0,
            cooldown_reason TEXT NOT NULL DEFAULT '');
        CREATE TABLE questions (id INTEGER PRIMARY KEY AUTOINCREMENT, task INTEGER NOT NULL, bot TEXT NOT NULL,
            question TEXT NOT NULL, options TEXT NOT NULL DEFAULT '[]', answer TEXT, created INTEGER NOT NULL,
            answered INTEGER NOT NULL DEFAULT 0, delivered INTEGER NOT NULL DEFAULT 0);
        CREATE TABLE goals (id INTEGER PRIMARY KEY AUTOINCREMENT, task INTEGER NOT NULL, position INTEGER NOT NULL,
            text TEXT NOT NULL, verdict TEXT NOT NULL DEFAULT '', note TEXT NOT NULL DEFAULT '');
        CREATE TABLE reports (task INTEGER PRIMARY KEY, bot TEXT NOT NULL, text TEXT NOT NULL, created INTEGER NOT NULL);
        CREATE TABLE notices (id INTEGER PRIMARY KEY AUTOINCREMENT, kind TEXT NOT NULL, text TEXT NOT NULL,
            task INTEGER NOT NULL DEFAULT 0, bot TEXT NOT NULL DEFAULT '', key TEXT NOT NULL DEFAULT '',
            closed INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL);
        CREATE TABLE asks (id INTEGER PRIMARY KEY AUTOINCREMENT, bot TEXT NOT NULL, session TEXT NOT NULL,
            directory TEXT NOT NULL DEFAULT '', command TEXT NOT NULL, reason TEXT NOT NULL,
            call_id TEXT NOT NULL DEFAULT '', agent_id TEXT NOT NULL DEFAULT '',
            closed INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL);
        CREATE TABLE events (id INTEGER PRIMARY KEY AUTOINCREMENT, at INTEGER NOT NULL,
            task INTEGER NOT NULL DEFAULT 0, bot TEXT NOT NULL DEFAULT '',
            kind TEXT NOT NULL, detail TEXT NOT NULL DEFAULT '');
        CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);
        INSERT INTO tasks (request, directory, created, updated) VALUES ('legacy v4 task', '/pw/workspace', 1000, 1000);
    )sql";
    char* errMsg = nullptr;
    ASSERT_EQ(sqlite3_exec(db, v4Sql, nullptr, nullptr, &errMsg), SQLITE_OK) << (errMsg ? errMsg : "");
    sqlite3_close(db);

    TaskList upgraded(path, [] {
        return std::int64_t(2000);
    });
    const auto loaded = upgraded.get(1);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->request, "legacy v4 task");
    EXPECT_EQ(loaded->umbrella, "");
    EXPECT_EQ(loaded->spawnState, "");
    EXPECT_EQ(loaded->workerPane, 0);
    EXPECT_FALSE(loaded->dispatchAssigned);
    EXPECT_TRUE(upgraded.leaseForDispatch(1, "nocti", "phosphor-works", "/pw/workspace", 60));
    EXPECT_TRUE(upgraded.get(1)->dispatchAssigned);
}

TEST(Tasks, MarkWorkerPaneExitedFreesSlotAndIsIdempotent)
{
    const TestDir dir("tasks-pane-exited");
    std::int64_t clock = 10000;
    TaskList list(dir.file("tasks.db"), [&clock] {
        return clock;
    });
    list.setSetting("max-workers", "1");

    const Task t1 = list.add({"first task", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task t2 = list.add({"second task", "/tmp/d", "", "", "", {}, "cli", "", false});
    ASSERT_TRUE(list.leaseForDispatch(t1.id, "aster", "pw", "/tmp/d", 60));
    list.recordWorker(t1.id, 77, "worker-T-1", "running");
    // Slot is full while t1 runs.
    EXPECT_FALSE(list.leaseForDispatch(t2.id, "nocti", "pw", "/tmp/d", 60));

    // Unrelated pane changes nothing.
    EXPECT_TRUE(list.markWorkerPaneExited(999, "closed").empty());

    // Closing pane 77 marks t1 exited, logs an event, clears pane/session, and frees the max-workers slot.
    const std::size_t eventsBefore = list.events(t1.id).size();
    const auto exited = list.markWorkerPaneExited(77, "worker pane closed");
    ASSERT_EQ(exited.size(), 1U);
    EXPECT_EQ(exited[0].id, t1.id);
    EXPECT_EQ(exited[0].spawnState, "exited");
    EXPECT_EQ(exited[0].workerPane, 0);
    EXPECT_TRUE(exited[0].workerSession.empty());
    EXPECT_EQ(exited[0].reason, "worker pane closed");
    EXPECT_EQ(list.events(t1.id).size(), eventsBefore + 1);
    EXPECT_EQ(list.events(t1.id).back().kind, "worker");
    EXPECT_EQ(list.events(t1.id).back().detail, "exited");

    // Repeated call is idempotent (no additional event).
    EXPECT_TRUE(list.markWorkerPaneExited(77, "worker pane closed").empty());
    EXPECT_EQ(list.events(t1.id).size(), eventsBefore + 1);

    // Slot is now free for t2.
    EXPECT_TRUE(list.leaseForDispatch(t2.id, "nocti", "pw", "/tmp/d", 60));
}

TEST(Tasks, ReleaseAndExpireSpawningLeasesPreventDeadlock)
{
    const TestDir dir("tasks-release-expire");
    std::int64_t clock = 20000;
    TaskList list(dir.file("tasks.db"), [&clock] {
        return clock;
    });
    list.setSetting("max-workers", "1");

    const Task t1 = list.add({"task 1", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task t2 = list.add({"task 2", "/tmp/d", "", "", "", {}, "cli", "", false});
    ASSERT_TRUE(list.leaseForDispatch(t1.id, "aster", "pw", "/tmp/d", 60));
    EXPECT_FALSE(list.leaseForDispatch(t2.id, "nocti", "pw", "/tmp/d", 60));

    // Invalid release state throws.
    EXPECT_THROW(list.releaseSpawnLease(t1.id, "running"), TaskError);

    // Releasing t1 to pending clears non-owner bot, logs dispatch_release, and frees max-workers immediately.
    EXPECT_TRUE(list.releaseSpawnLease(t1.id, "pending", "rate limited"));
    const Task afterRelease = *list.get(t1.id);
    EXPECT_EQ(afterRelease.spawnState, "pending");
    EXPECT_TRUE(afterRelease.bot.empty());
    EXPECT_EQ(afterRelease.reason, "rate limited");
    EXPECT_EQ(list.events(t1.id).back().kind, "dispatch_release");
    // Repeat is idempotent no-op.
    EXPECT_FALSE(list.releaseSpawnLease(t1.id, "pending", "rate limited"));

    // Now t2 can lease and transition to running; releaseSpawnLease must never clobber a running worker.
    ASSERT_TRUE(list.leaseForDispatch(t2.id, "nocti", "pw", "/tmp/d", 60));
    list.recordWorker(t2.id, 15, "", "running");
    EXPECT_FALSE(list.releaseSpawnLease(t2.id, "failed", "stale error"));
    EXPECT_EQ(list.get(t2.id)->spawnState, "running");
    EXPECT_EQ(list.get(t2.id)->workerPane, 15);

    // Crashed/stale spawning lease expires cleanly past TTL, preserving owner-assigned bot while clearing non-owner.
    list.setSetting("max-workers", "3");
    const Task tOwner = list.add({"owner task", "/tmp/d", "phee", "", "owner", {}, "cli", "", false});
    ASSERT_TRUE(list.leaseForDispatch(t1.id, "aster", "pw", "/tmp/d", 60));
    ASSERT_TRUE(list.leaseForDispatch(tOwner.id, "phee", "pw", "/tmp/d", 60));
    // Within TTL: nothing expires.
    clock += 59;
    EXPECT_EQ(list.expireStaleSpawningLeases(60), 0);
    // Past TTL: both expire to pending; non-owner bot clears, owner bot stays.
    clock += 2;
    EXPECT_EQ(list.expireStaleSpawningLeases(60), 2);
    EXPECT_EQ(list.get(t1.id)->spawnState, "pending");
    EXPECT_TRUE(list.get(t1.id)->bot.empty());
    EXPECT_EQ(list.events(t1.id).back().kind, "dispatch_expired");
    EXPECT_EQ(list.get(tOwner.id)->spawnState, "pending");
    EXPECT_EQ(list.get(tOwner.id)->bot, "phee");
    // Repeat is idempotent.
    EXPECT_EQ(list.expireStaleSpawningLeases(60), 0);
}

TEST(Tasks, ReconcileWorkersRespectsGraceLivePanesAndDetachedSessions)
{
    const TestDir dir("tasks-reconcile");
    std::int64_t clock = 30000;
    TaskList list(dir.file("tasks.db"), [&clock] {
        return clock;
    });

    const Task paneDead = list.add({"pane dead", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task paneAlive = list.add({"pane alive", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task sessDead = list.add({"sess dead", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task sessAlive = list.add({"sess alive", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task dualAliveBySess = list.add({"dual alive by sess", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task inGrace = list.add({"in grace", "/tmp/d", "", "", "", {}, "cli", "", false});

    list.recordWorker(paneDead.id, 10, "", "running");
    list.recordWorker(paneAlive.id, 11, "", "running");
    list.recordWorker(sessDead.id, 0, "worker-dead", "running");
    list.recordWorker(sessAlive.id, 0, "worker-alive", "running");
    list.recordWorker(dualAliveBySess.id, 12, "worker-detached", "running");

    // Advance past 30s grace for the first five, then start inGrace inside grace window.
    clock += 35;
    list.recordWorker(inGrace.id, 13, "", "running");

    // Fail-safe: unknown inventory reaps nothing.
    LiveInventory unknown;
    EXPECT_TRUE(list.reconcileWorkers(unknown, 30).empty());

    // Only panes known (sessions unknown): paneDead is reaped, sessDead & dualAliveBySess are kept fail-safe.
    LiveInventory panesOnly;
    panesOnly.panesKnown = true;
    panesOnly.panes = {11};
    const auto first = list.reconcileWorkers(panesOnly, 30);
    ASSERT_EQ(first.size(), 1U);
    EXPECT_EQ(first[0].id, paneDead.id);
    EXPECT_EQ(list.get(paneDead.id)->spawnState, "exited");
    EXPECT_EQ(list.get(paneDead.id)->workerPane, 0);
    EXPECT_EQ(list.get(sessDead.id)->spawnState, "running");
    EXPECT_EQ(list.get(dualAliveBySess.id)->spawnState, "running");
    EXPECT_EQ(list.get(inGrace.id)->spawnState, "running");

    // Both panes and sessions known: sessDead is reaped; paneAlive, sessAlive, dualAliveBySess and inGrace survive.
    LiveInventory full;
    full.panesKnown = true;
    full.panes = {11};
    full.sessionsKnown = true;
    full.sessions = {"worker-alive", "worker-detached"};
    const auto second = list.reconcileWorkers(full, 30);
    ASSERT_EQ(second.size(), 1U);
    EXPECT_EQ(second[0].id, sessDead.id);
    EXPECT_EQ(list.get(sessDead.id)->spawnState, "exited");
    EXPECT_TRUE(list.get(sessDead.id)->workerSession.empty());
    EXPECT_EQ(list.get(paneAlive.id)->spawnState, "running");
    EXPECT_EQ(list.get(sessAlive.id)->spawnState, "running");
    EXPECT_EQ(list.get(dualAliveBySess.id)->spawnState, "running");
    EXPECT_EQ(list.get(inGrace.id)->spawnState, "running");

    // Once grace window passes, inGrace is reaped too.
    clock += 31;
    const auto third = list.reconcileWorkers(full, 30);
    ASSERT_EQ(third.size(), 1U);
    EXPECT_EQ(third[0].id, inGrace.id);
    EXPECT_EQ(list.get(inGrace.id)->spawnState, "exited");
}

TEST(Tasks, DispatchAssignedFlagOwnershipReleaseAndReconcileEdgeCases)
{
    const TestDir dir("tasks-dispatch-assigned");
    std::int64_t clock = 40000;
    TaskList list(dir.file("tasks.db"), [&clock] {
        return clock;
    });
    list.setSetting("max-workers", "4");

    // Owner-sized task (--big, routeStep="owner", no bot): dispatch assigns bot and marks dispatchAssigned=true.
    const Task sized = list.add({"big feature", "/tmp/d", "", "big", "owner", {}, "cli", "", false});
    ASSERT_TRUE(list.leaseForDispatch(sized.id, "aster", "pw", "/tmp/d", 60));
    EXPECT_TRUE(list.get(sized.id)->dispatchAssigned);
    EXPECT_EQ(list.get(sized.id)->bot, "aster");

    // Expected-bot mismatch must not release another bot's spawning lease.
    EXPECT_FALSE(list.releaseSpawnLease(sized.id, "pending", "wrong bot", "nocti"));
    EXPECT_EQ(list.get(sized.id)->spawnState, "spawning");
    EXPECT_EQ(list.get(sized.id)->bot, "aster");

    // Matching expectedBot releases to pending and clears dispatch-assigned bot even though routeStep=="owner".
    EXPECT_TRUE(list.releaseSpawnLease(sized.id, "pending", "retry elsewhere", "aster"));
    EXPECT_EQ(list.get(sized.id)->spawnState, "pending");
    EXPECT_TRUE(list.get(sized.id)->bot.empty());
    EXPECT_FALSE(list.get(sized.id)->dispatchAssigned);

    // Owner-sized task leased again and released to failed preserves dispatch-assigned bot for diagnostics.
    ASSERT_TRUE(list.leaseForDispatch(sized.id, "aster", "pw", "/tmp/d", 60));
    EXPECT_TRUE(list.releaseSpawnLease(sized.id, "failed", "launch failed", "aster"));
    EXPECT_EQ(list.get(sized.id)->spawnState, "failed");
    EXPECT_EQ(list.get(sized.id)->bot, "aster");

    // Owner-assigned task (--bot phee / give) preserves bot on pending release and expiry.
    const Task owned = list.add({"owner bot task", "/tmp/d", "phee", "", "owner", {}, "cli", "", false});
    ASSERT_TRUE(list.leaseForDispatch(owned.id, "phee", "pw", "/tmp/d", 60));
    EXPECT_FALSE(list.get(owned.id)->dispatchAssigned);
    EXPECT_TRUE(list.releaseSpawnLease(owned.id, "pending", "rate limited", "phee"));
    EXPECT_EQ(list.get(owned.id)->bot, "phee");

    // Owner-sized task with expired lease clears bot on expiry and allows failover to another bot.
    const Task sized2 = list.add({"big failover", "/tmp/d", "", "big", "owner", {}, "cli", "", false});
    ASSERT_TRUE(list.leaseForDispatch(sized2.id, "aster", "pw", "/tmp/d", 60));
    clock += 61;
    EXPECT_EQ(list.expireStaleSpawningLeases(60), 1);
    EXPECT_TRUE(list.get(sized2.id)->bot.empty());
    EXPECT_FALSE(list.get(sized2.id)->dispatchAssigned);
    EXPECT_TRUE(list.leaseForDispatch(sized2.id, "nocti", "pw", "/tmp/d", 60));

    // sessionsKnown-only (panesKnown=false) reaps session-only worker while keeping pane-only & dual workers.
    const Task sessOnly = list.add({"sess only", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task paneOnly = list.add({"pane only", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task dualGone = list.add({"dual gone", "/tmp/d", "", "", "", {}, "cli", "", false});
    const Task finished = list.add({"finished task", "/tmp/d", "", "", "", {}, "cli", "", false});
    list.recordWorker(sessOnly.id, 0, "dead-sess", "running");
    list.recordWorker(paneOnly.id, 55, "", "running");
    list.recordWorker(dualGone.id, 56, "dual-sess", "running");
    list.recordWorker(finished.id, 57, "fin-sess", "running");
    list.claim(finished.id, "nocti", "claude-1");
    list.finish(finished.id, "nocti", "done");

    clock += 35;
    LiveInventory sessionsOnly;
    sessionsOnly.sessionsKnown = true;
    sessionsOnly.sessions = {"other"};
    const auto reapedSess = list.reconcileWorkers(sessionsOnly, 30);
    ASSERT_EQ(reapedSess.size(), 1U);
    EXPECT_EQ(reapedSess[0].id, sessOnly.id);
    EXPECT_EQ(list.get(paneOnly.id)->spawnState, "running");
    EXPECT_EQ(list.get(dualGone.id)->spawnState, "running");

    // Dual-tracked worker is reaped when both pane and session disappear; finished task is untouched.
    LiveInventory bothEmpty;
    bothEmpty.panesKnown = true;
    bothEmpty.sessionsKnown = true;
    const auto reapedBoth = list.reconcileWorkers(bothEmpty, 30);
    ASSERT_EQ(reapedBoth.size(), 2U);
    EXPECT_EQ(list.get(paneOnly.id)->spawnState, "exited");
    EXPECT_EQ(list.get(dualGone.id)->spawnState, "exited");
    EXPECT_EQ(list.get(finished.id)->state, "done");
    EXPECT_EQ(list.get(finished.id)->workerPane, 57);
    EXPECT_TRUE(list.markWorkerPaneExited(57, "closed").empty());
}

TEST(Tasks, MigratesSchemaV6ToV7AndManagesSystems)
{
    const TestDir dir("tasks-systems");
    const std::string path = dir.file("tasks.db");
    // Build a v6 schema database (from v1 + v2 + v3 + v5/v6 columns, no systems table yet).
    runSql(path, FormatOne);
    runSql(path, FormatTwoMore);
    runSql(path, FormatThreeMore);
    runSql(path, R"sql(
        ALTER TABLE asks ADD COLUMN agent TEXT NOT NULL DEFAULT '';
        ALTER TABLE tasks ADD COLUMN umbrella TEXT NOT NULL DEFAULT '';
        ALTER TABLE tasks ADD COLUMN spawn_state TEXT NOT NULL DEFAULT '';
        ALTER TABLE tasks ADD COLUMN worker_pane INTEGER NOT NULL DEFAULT 0;
        ALTER TABLE tasks ADD COLUMN worker_session TEXT NOT NULL DEFAULT '';
        ALTER TABLE tasks ADD COLUMN spawn_attempts INTEGER NOT NULL DEFAULT 0;
        ALTER TABLE tasks ADD COLUMN dispatch_assigned INTEGER NOT NULL DEFAULT 0;
        PRAGMA user_version = 6;
    )sql");
    ASSERT_EQ(formatOf(path), 6);

    std::int64_t clock = 5000;
    TaskList list(path, [&] {
        return clock;
    });
    EXPECT_EQ(formatOf(path), 7);
    ASSERT_TRUE(list.get(1));
    EXPECT_EQ(list.get(1)->request, "a task of the old format");
    EXPECT_TRUE(list.systems().empty());

    // Register, upsert, filter, status update, and remove.
    SystemRow gpuBox;
    gpuBox.name = "builder-gpu.1";
    gpuBox.host = "gpu1.lan";
    gpuBox.kind = "gpu-builder";
    gpuBox.arch = " x86_64\x07 ";
    gpuBox.gpu = "RTX 4090\n24GB";
    gpuBox.slots = 4;
    gpuBox.tags = {"cuda", "nix", "cuda"};
    gpuBox.status = "online";
    gpuBox.notes = " primary\x01 builder ";
    const SystemRow saved = list.registerSystem(gpuBox);
    EXPECT_EQ(saved.name, "builder-gpu.1");
    EXPECT_EQ(saved.host, "gpu1.lan");
    EXPECT_EQ(saved.kind, "gpu-builder");
    EXPECT_EQ(saved.arch, "x86_64");
    EXPECT_EQ(saved.gpu, "RTX 409024GB");
    EXPECT_EQ(saved.slots, 4);
    EXPECT_EQ(saved.tags, (std::vector<std::string>{"cuda", "nix"}));
    EXPECT_EQ(saved.status, "online");
    EXPECT_EQ(saved.notes, "primary builder");
    EXPECT_EQ(saved.updatedAt, 5000);

    // Repeating registerSystem with identical fields is a no-op (same updated_at, no extra event).
    const auto eventsBeforeRepeat = list.events(0, 100).size();
    clock = 5050;
    const SystemRow repeated = list.registerSystem(gpuBox);
    EXPECT_EQ(repeated.updatedAt, 5000);
    EXPECT_EQ(list.events(0, 100).size(), eventsBeforeRepeat);

    SystemRow armBox;
    armBox.name = "pi-arm";
    armBox.host = "10.0.0.5";
    armBox.kind = "arm64";
    armBox.slots = 2;
    list.registerSystem(armBox);

    EXPECT_EQ(list.systems().size(), 2U);
    const auto gpuOnly = list.systems("gpu-builder");
    ASSERT_EQ(gpuOnly.size(), 1U);
    EXPECT_EQ(gpuOnly[0].name, "builder-gpu.1");
    EXPECT_THROW(list.systems("mainframe"), TaskError);

    // Upsert updates existing row.
    clock = 5100;
    gpuBox.slots = 6;
    const SystemRow upserted = list.registerSystem(gpuBox);
    EXPECT_EQ(upserted.slots, 6);
    EXPECT_EQ(upserted.updatedAt, 5100);
    EXPECT_EQ(list.system("builder-gpu.1")->slots, 6);

    // Status update preserves notes when omitted, updates notes when provided, and is idempotent.
    clock = 5200;
    const SystemRow busy = list.setSystemStatus("builder-gpu.1", "busy");
    EXPECT_EQ(busy.status, "busy");
    EXPECT_EQ(busy.notes, "primary builder");
    EXPECT_EQ(busy.updatedAt, 5200);
    clock = 5300;
    const SystemRow busyRepeat = list.setSystemStatus("builder-gpu.1", "busy");
    EXPECT_EQ(busyRepeat.updatedAt, 5200);
    const SystemRow offline = list.setSystemStatus("builder-gpu.1", "offline", "maintenance");
    EXPECT_EQ(offline.status, "offline");
    EXPECT_EQ(offline.notes, "maintenance");
    EXPECT_EQ(offline.updatedAt, 5300);
    EXPECT_THROW(list.setSystemStatus("missing", "online"), TaskError);

    // Validation rejections.
    EXPECT_THROW(list.registerSystem({"BadName", "h", "server"}), TaskError);
    EXPECT_THROW(list.registerSystem({"-lead", "h", "server"}), TaskError);
    EXPECT_THROW(list.registerSystem({"ok", "bad host", "server"}), TaskError);
    EXPECT_THROW(list.registerSystem({"ok", "h", "toaster"}), TaskError);
    EXPECT_THROW(list.registerSystem({"ok", "h", "server", "", "", 0}), TaskError);
    EXPECT_THROW(list.registerSystem({"ok", "h", "server", "", "", 65}), TaskError);
    EXPECT_THROW(list.registerSystem({"ok", "h", "server", "", "", 1, {}, "broken"}), TaskError);
    EXPECT_THROW(list.registerSystem({"ok", "h", "server", "", "", 1, {"   "}}), TaskError);
    std::vector<std::string> tooManyTags;
    for (int i = 0; i < 17; ++i)
        tooManyTags.push_back(std::format("t{}", i));
    EXPECT_THROW(list.registerSystem({"ok", "h", "server", "", "", 1, tooManyTags}), TaskError);

    EXPECT_TRUE(list.removeSystem("pi-arm"));
    EXPECT_FALSE(list.removeSystem("pi-arm"));
    EXPECT_FALSE(list.system("pi-arm"));
    EXPECT_EQ(list.systems().size(), 1U);
}
