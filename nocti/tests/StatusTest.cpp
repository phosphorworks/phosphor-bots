// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Status.h"

#include "TestDir.h"
#include "Usage.h"

#include <gtest/gtest.h>

#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

constexpr std::int64_t Now = 1'000'000;

/// What run-slot, pr-wait and afterglow print, by the last word of the program's path.
CommandRunner fakeTools(std::vector<std::vector<std::string>>* calls = nullptr)
{
    return [calls](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (calls)
            calls->push_back(argv);
        if (argv[0].ends_with("/run-slot"))
            return Json{
                {"slots",
                 {{{"slot", 1},
                   {"state", "held"},
                   {"pid", 4242},
                   {"holder", "nocti"},
                   {"command", {"cmake", "--build", "build", "-j12"}},
                   {"cwd", "/w"},
                   {"since", Now - 242},
                   {"exclusive", false},
                   {"idle_seconds", 400}},
                  {{"slot", 2}, {"state", "free"}}}},
                {"waiters", {{{"pid", 4300}, {"holder", "phee"}, {"command", {"ctest"}}, {"since", Now - 100}}}}}
                .dump();
        if (argv[0].ends_with("/pr-wait"))
            return Json{{"runs",
                         {{{"pid", 5000},
                           {"merge", true},
                           {"prs",
                            {{{"pr", "workspace#70"},
                              {"result", nullptr},
                              {"checks_passed", 5},
                              {"checks_total", 7},
                              {"waits_for_merge", true}}}}}}}}
                .dump();
        if (argv[0] == "afterglow")
            return Json::array({{{"name", "nocti"},
                                 {"attached", true},
                                 {"tabs", 2},
                                 {"panes", 3},
                                 {"created", Now - 11520},
                                 {"used", Now}},
                                {{"name", "phee"},
                                 {"attached", false},
                                 {"tabs", 1},
                                 {"panes", 1},
                                 {"created", Now - 7200},
                                 {"used", Now - 600}}})
                .dump();
        return std::nullopt;
    };
}

} // namespace

TEST(Status, GathersTheBotsTasksSlotsWaitsSessionsAndNotices)
{
    const TestDir dir("status");
    TaskList list(dir.file("tasks.db"), [] {
        return Now - 50;
    });
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", dir.dir("state/nocti"), 0, {}, 0, {}});
    list.registerBot({"phee", "claude-2", "claude", "", "", dir.dir("state/phee"), 0, {}, 0, {}});
    list.setCooldown("phee", Now + 3600, "a rate limit");
    list.add({"check the OBS rebuild of 3.6.2", "/pw/workspace", "", "", "", {}, "cli", "", false});
    list.add({"a task that waits", "", "", "", "", {}, "cli", "", false});
    list.claim(1, "nocti", "claude-1");
    TaskChange change;
    change.state = "working";
    change.prs = {"packaging#70"};
    list.update(1, "nocti", change);
    list.setReason(2, "no .claude setup");
    Usage usage;
    usage.fiveHour = UsageWindow{62, Now + 5000, Now - 240};
    writeUsage(usagePath(dir.file("state/nocti")), usage);

    std::vector<std::vector<std::string>> calls;
    StatusSources sources;
    sources.run = fakeTools(&calls);
    sources.locked = [&](const std::string& path) {
        return path == dir.file("state/nocti") + "/nocti.lock";
    };
    sources.root = "/pw";
    sources.now = Now;
    const Json status = gatherStatus(list, sources);
    ASSERT_EQ(status["bots"].size(), 2U);
    EXPECT_TRUE(status["bots"][0]["session"]);
    EXPECT_FALSE(status["bots"][1]["session"]);
    EXPECT_EQ(status["bots"][0]["task"]["id"], "T-1");
    EXPECT_TRUE(status["bots"][1]["task"].is_null());
    EXPECT_EQ(status["bots"][0]["usage"]["five_hour"]["used"], 62);
    EXPECT_TRUE(status["bots"][0]["usage"]["seven_day"].is_null());
    EXPECT_TRUE(status["bots"][1]["cooling_down"]);
    EXPECT_EQ(status["counts"], (Json{{"open", 1}, {"active", 2}, {"done_today", 0}}));
    EXPECT_EQ(status["slots"].size(), 2U);
    EXPECT_EQ(status["pr_waits"][0]["prs"][0]["pr"], "workspace#70");
    EXPECT_EQ(status["sessions"].size(), 2U);
    ASSERT_EQ(calls.size(), 3U);
    EXPECT_EQ(calls[0], (std::vector<std::string>{"/pw/workspace/tools/run-slot", "--status", "--json"}));
    EXPECT_EQ(calls[1], (std::vector<std::string>{"/pw/workspace/tools/pr-wait", "--status", "--json"}));
    EXPECT_EQ(calls[2], (std::vector<std::string>{"afterglow", "mux", "ls", "--json"}));

    const std::string text = statusText(status, Now);
    for (const char* line :
         {"bots      ● nocti  T-1    working     claude-1  5h 62% · 7d unknown  4m ago\n",
          "          ✕ phee   -      no session  claude-2  5h unknown · 7d unknown  no reading\n",
          "            cooldown until ", " (a rate limit)\n", "tasks     2 active · 1 open · 0 done today\n",
          "          T-2 open · a task that waits [no .claude setup]\n", "slots     1 nocti 4m idle 6m · 2 free\n",
          "          waits: phee 1m\n", "pr waits  workspace#70 5/7\n", "sessions  nocti, phee · oldest up 3h 12m\n",
          "windows   1 · shows nocti · phee hidden at ", "notices   ", " cooldown phee: a rate limit\n"})
        EXPECT_NE(text.find(line), std::string::npos) << line << "\n" << text;
}

TEST(Status, ASourceWithNoAnswerIsUnknown)
{
    const TestDir dir("status");
    TaskList list(dir.file("tasks.db"));
    StatusSources sources;
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        return argv[0] == "afterglow" ? std::optional<std::string>("not json") : std::nullopt;
    };
    sources.root = "/pw";
    sources.now = Now;
    Json status = gatherStatus(list, sources);
    EXPECT_TRUE(status["slots"].is_null());
    EXPECT_TRUE(status["pr_waits"].is_null());
    EXPECT_TRUE(status["sessions"].is_null());
    const std::string text = statusText(status, Now);
    EXPECT_NE(text.find("unknown: run-slot gave no answer"), std::string::npos);
    EXPECT_NE(text.find("unknown: pr-wait gave no answer"), std::string::npos);
    EXPECT_NE(text.find("unknown: afterglow gave no answer"), std::string::npos);
    EXPECT_NE(text.find("none: a bot is in the list after its first session"), std::string::npos);
    // With no root, the tools of the workspace are not started at all.
    int started = 0;
    sources.root.clear();
    sources.run = [&](const std::vector<std::string>& argv) -> std::optional<std::string> {
        started += argv[0] != "afterglow";
        return std::nullopt;
    };
    gatherStatus(list, sources);
    EXPECT_EQ(started, 0);
}

TEST(Status, ValuesOfOtherTypesDoNotStopIt)
{
    const TestDir dir("status");
    TaskList list(dir.file("tasks.db"));
    StatusSources sources;
    sources.root = "/pw";
    sources.now = Now;
    // run-slot gives null for a flag that an old record lacks, and a list can hold what is no object.
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return R"({"slots": [{"slot": 1, "state": "held", "exclusive": null, "holder": 7, "since": "x",
                       "idle_seconds": 1e300, "command": "make"}, 5, {"slot": 2, "state": "free"}],
                       "waiters": [null]})";
        if (argv[0].ends_with("/pr-wait"))
            return R"({"runs": [{"prs": [{"pr": "a#1", "waits_for_merge": null, "checks_total": "7"}, 3]}, "x"]})";
        return R"([{"name": "s", "attached": null, "tabs": "2"}, 4])";
    };
    const std::string text = statusText(gatherStatus(list, sources), Now);
    EXPECT_NE(text.find("slots     1 no name "), std::string::npos) << text;
    EXPECT_NE(text.find(" · 2 free\n"), std::string::npos) << text;
    EXPECT_NE(text.find("pr waits  a#1 0/0\n"), std::string::npos) << text;
    EXPECT_NE(text.find("windows   0 · s not shown yet\n"), std::string::npos) << text;
}

TEST(Status, TheNoticeOfACooldownGoesWhenTheCooldownEnds)
{
    const TestDir dir("status");
    std::int64_t clock = Now;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    list.setCooldown("phee", Now + 100, "a rate limit");
    EXPECT_EQ(list.notices().size(), 1U);
    clock = Now + 101; // no command ended it
    EXPECT_TRUE(list.notices().empty());
}

TEST(Status, ALockIsReadWithoutTakingIt)
{
    const TestDir dir("status");
    const std::string path = dir.file("nocti.lock");
    EXPECT_FALSE(flockHeld(path)); // no file
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    EXPECT_FALSE(flockHeld(path));
    ASSERT_EQ(::flock(fd, LOCK_EX | LOCK_NB), 0);
#ifdef __linux__
    EXPECT_TRUE(flockHeld(path));
#else
    EXPECT_FALSE(flockHeld(path)); // no /proc/locks
#endif
    // The reader took no lock: a second descriptor still cannot get it, and the first still has it.
    const int other = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    EXPECT_NE(::flock(other, LOCK_EX | LOCK_NB), 0);
    ::close(other);
    ::close(fd);
    EXPECT_FALSE(flockHeld(path));
}

TEST(Status, ARouterHasItsModelAndTheTasksThatItOpenedToday)
{
    const TestDir dir("status");
    TaskList list(dir.file("tasks.db"), [] {
        return Now - 50;
    });
    list.registerBot({"tavi", "", "router", "", "qwen3-route:8b", dir.dir("state/tavi"), 0, {}, 0, {}});
    NewTask routed;
    routed.request = "a routed task";
    routed.source = "tavi";
    list.add(routed);
    list.add({"a task of the owner", "", "", "", "", {}, "cli", "", false});
    StatusSources sources;
    sources.locked = [](const std::string&) {
        return true;
    };
    sources.now = Now;
    sources.dayStart = Now - 3600;
    const Json status = gatherStatus(list, sources);
    EXPECT_EQ(status["bots"][0]["routed_today"], 1);
    EXPECT_NE(statusText(status, Now).find("bots      ◆ tavi  running · qwen3-route:8b · 1 routed today\n"),
              std::string::npos)
        << statusText(status, Now);
    // A task of yesterday is no route of today.
    sources.dayStart = Now;
    EXPECT_EQ(gatherStatus(list, sources)["bots"][0]["routed_today"], 0);
}
