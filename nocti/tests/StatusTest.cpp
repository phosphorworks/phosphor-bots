// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Status.h"

#include "Session.h"
#include "TestDir.h"
#include "Usage.h"

#include <gtest/gtest.h>

#include <ctime>

#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <cerrno>
#include <sys/prctl.h>
#include <sys/wait.h>
#endif

using namespace Nocti;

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

TEST(Status, TheAgeIsThatOfTheReadingThatThereIs)
{
    const TestDir dir("status");
    TaskList list(dir.file("tasks.db"));
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", dir.dir("state/nocti"), 0, {}, 0, {}});
    Usage usage;
    usage.sevenDay = UsageWindow{18, Now + 90000, Now - 120};
    writeUsage(usagePath(dir.file("state/nocti")), usage);
    StatusSources sources;
    sources.now = Now;
    const std::string text = statusText(gatherStatus(list, sources), Now);
    EXPECT_NE(text.find("5h unknown · 7d 18%  2m ago\n"), std::string::npos) << text;
}

TEST(Status, ATimeOfAnotherDayHasItsDay)
{
    const auto at = [](int year, int month, int day, int hour) {
        std::tm local{};
        local.tm_year = year - 1900;
        local.tm_mon = month - 1;
        local.tm_mday = day;
        local.tm_hour = hour;
        local.tm_isdst = -1;
        return std::int64_t(std::mktime(&local));
    };
    const std::int64_t now = at(2026, 12, 22, 14); // a Tuesday
    EXPECT_EQ(dayClockText(at(2026, 12, 22, 23), now), "23:00");
    EXPECT_EQ(dayClockText(at(2026, 12, 23, 0), now), "Wed 00:00");
    EXPECT_EQ(dayClockText(at(2026, 12, 26, 11), now), "Sat 11:00");
    // In a week, the name of the day would read as today.
    EXPECT_EQ(dayClockText(at(2026, 12, 29, 11), now), "29 Dec 11:00");
    EXPECT_EQ(dayClockText(at(2027, 1, 2, 11), now), "2 Jan 11:00");
    EXPECT_EQ(dayClockText(at(2026, 12, 21, 11), now), "21 Dec 11:00");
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

TEST(Status, ParsesLockFilesAndMountInfoDevices)
{
    unsigned int maj = 0;
    unsigned int min = 0;
    unsigned long long inode = 0;
    ASSERT_TRUE(parseLockFile("00:2b:8993152", maj, min, inode));
    EXPECT_EQ(maj, 0x00U);
    EXPECT_EQ(min, 0x2bU);
    EXPECT_EQ(inode, 8993152ULL);
    ASSERT_TRUE(parseLockFile("fe:1a:42", maj, min, inode));
    EXPECT_EQ(maj, 0xfeU);
    EXPECT_EQ(min, 0x1aU);
    EXPECT_EQ(inode, 42ULL);
    EXPECT_FALSE(parseLockFile("00:2b", maj, min, inode));
    EXPECT_FALSE(parseLockFile(":2b:1", maj, min, inode));
    EXPECT_FALSE(parseLockFile("00:zz:1", maj, min, inode));
    EXPECT_FALSE(parseLockFile("00:2b:1x", maj, min, inode));

    constexpr std::string_view MountInfo =
        "42 1 0:36 /@ / rw,noatime - btrfs /dev/nvme0n1p2 rw,subvol=/@\n"
        "63 42 0:36 /@home /home rw,noatime - btrfs /dev/nvme0n1p2 rw,subvol=/@home\n"
        "210 42 0:61 / /tmp rw,noatime - tmpfs tmpfs rw\n"
        "300 42 0:75 / /container rw,relatime shared:1 - overlay overlay rw,lowerdir=/l,upperdir=/u\n"
        "301 42 0:91 / /fuse rw,nosuid - fuse.fuse-overlayfs fuse-overlayfs rw\n";
    const auto homeDev = mountDeviceInInfo(MountInfo, 63);
    ASSERT_TRUE(homeDev);
    EXPECT_EQ(homeDev->major, 0U);
    EXPECT_EQ(homeDev->minor, 36U);
    EXPECT_FALSE(homeDev->stacked);
    const auto tmpDev = mountDeviceInInfo(MountInfo, 210);
    ASSERT_TRUE(tmpDev);
    EXPECT_EQ(tmpDev->major, 0U);
    EXPECT_EQ(tmpDev->minor, 61U);
    EXPECT_FALSE(tmpDev->stacked);
    const auto overlayDev = mountDeviceInInfo(MountInfo, 300);
    ASSERT_TRUE(overlayDev);
    EXPECT_EQ(overlayDev->major, 0U);
    EXPECT_EQ(overlayDev->minor, 75U);
    EXPECT_TRUE(overlayDev->stacked);
    const auto fuseOverlayDev = mountDeviceInInfo(MountInfo, 301);
    ASSERT_TRUE(fuseOverlayDev);
    EXPECT_TRUE(fuseOverlayDev->stacked);
    EXPECT_FALSE(mountDeviceInInfo(MountInfo, 999));
    EXPECT_FALSE(mountDeviceInInfo("63 42 bad /home /home\n", 63));
}

#ifdef __linux__
TEST(Status, ALockOfANonDumpableProcessIsStillSeen)
{
    struct FdGuard
    {
        int fd = -1;
        ~FdGuard()
        {
            close();
        }
        void close()
        {
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
        }
    };
    struct ChildGuard
    {
        pid_t pid = -1;
        ~ChildGuard()
        {
            reap();
        }
        bool reap()
        {
            if (pid <= 0)
                return true;
            int waitStatus = 0;
            pid_t waited = -1;
            do {
                waited = ::waitpid(pid, &waitStatus, 0);
            } while (waited < 0 && errno == EINTR);
            const bool ok = waited == pid;
            pid = -1;
            return ok;
        }
    };

    const TestDir dir("status");
    const std::string path = dir.file("nocti.lock");
    // Destroy stopWrite before child so an early return unblocks the child before waitpid().
    ChildGuard child;
    int readyRaw[2]{-1, -1};
    ASSERT_EQ(::pipe(readyRaw), 0);
    FdGuard readyRead{readyRaw[0]};
    FdGuard readyWrite{readyRaw[1]};
    int stopRaw[2]{-1, -1};
    ASSERT_EQ(::pipe(stopRaw), 0);
    FdGuard stopRead{stopRaw[0]};
    FdGuard stopWrite{stopRaw[1]};

    const pid_t forked = ::fork();
    ASSERT_GE(forked, 0);
    if (forked == 0) {
        readyRead.close();
        stopWrite.close();
        const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        const char ok =
            (fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0 && ::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0) ? '1' : '0';
        ssize_t written = -1;
        do {
            written = ::write(readyWrite.fd, &ok, 1);
        } while (written < 0 && errno == EINTR);
        char done = 0;
        ssize_t got = -1;
        do {
            got = ::read(stopRead.fd, &done, 1);
        } while (got < 0 && errno == EINTR);
        ::_exit(ok == '1' ? 0 : 1);
    }
    child.pid = forked;
    readyWrite.close();
    stopRead.close();

    char ready = '0';
    ssize_t got = -1;
    do {
        got = ::read(readyRead.fd, &ready, 1);
    } while (got < 0 && errno == EINTR);
    readyRead.close();
    EXPECT_EQ(got, 1);
    EXPECT_EQ(ready, '1');
    EXPECT_TRUE(flockHeld(path));
    stopWrite.close();
    EXPECT_TRUE(child.reap());
    EXPECT_FALSE(flockHeld(path));
}
#endif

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

TEST(Status, ClassifyBotLivenessCoversAllGroundTruthStates)
{
    // Unlocked bot is always gone, even if stale session.json claims active=true and owed>0.
    {
        BotLivenessInput in;
        in.lockHeld = false;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.updatedAt = Now - 5;
        in.session.awaited.push_back({10, 20, Now - 5, 1});
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "gone");
        EXPECT_TRUE(res.ended);
    }

    // Locked bot whose session.json explicitly wrote active=false is gone.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = false;
        in.session.updatedAt = Now - 2;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "gone");
        EXPECT_TRUE(res.ended);
    }

    // Locked bot with SessionEnd hook and nothing armed/owed is gone.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.updatedAt = Now - 10;
        in.session.lastHookEvent = "SessionEnd";
        in.session.lastHookAt = Now - 5;
        in.session.nextArmed = false;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "gone");
        EXPECT_TRUE(res.ended);
    }

    // Locked bot waiting on owner or cooling down is waits.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.needsOwner = true;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "waits");
        EXPECT_FALSE(res.ended);
    }
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.coolingDown = true;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "waits");
        EXPECT_FALSE(res.ended);
    }

    // Locked bot working on a task, owing a Discord reply, or recently active & unarmed is works.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasWorkingTask = true;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "works");
        EXPECT_FALSE(res.ended);
    }
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.nextArmed = true;
        in.session.updatedAt = Now - 500;
        in.session.awaited.push_back({10, 20, Now - 10, 1});
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "works");
        EXPECT_FALSE(res.ended);
    }
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.nextArmed = false;
        in.session.updatedAt = Now - 30;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "works");
        EXPECT_FALSE(res.ended);
    }

    // Locked bot parked in discord_next or silent past active window is quiet.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.nextArmed = true;
        in.session.updatedAt = Now - 10;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "quiet");
        EXPECT_FALSE(res.ended);
    }
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.nextArmed = false;
        in.session.updatedAt = Now - ActiveLivenessWindowSeconds - 10;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "quiet");
        EXPECT_FALSE(res.ended);
    }

    // Locked router daemon is works; locked bot with no session file is quiet.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.isRouter = true;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "works");
        EXPECT_FALSE(res.ended);
    }
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = false;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "quiet");
        EXPECT_FALSE(res.ended);
    }

    // Restarted session (updatedAt > lastHookAt after SessionEnd) is live, not gone.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.lastHookEvent = "SessionEnd";
        in.session.lastHookAt = Now - 20;
        in.session.updatedAt = Now - 5;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "works");
        EXPECT_FALSE(res.ended);
    }

    // needsOwner takes precedence over hasWorkingTask.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasWorkingTask = true;
        in.needsOwner = true;
        in.now = Now;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "waits");
        EXPECT_FALSE(res.ended);
    }

    // now <= 0 must not treat a stale unarmed session as works.
    {
        BotLivenessInput in;
        in.lockHeld = true;
        in.hasSessionFile = true;
        in.session.active = true;
        in.session.nextArmed = false;
        in.session.updatedAt = Now - 5000;
        in.now = 0;
        const BotLiveness res = classifyBotLiveness(in);
        EXPECT_EQ(res.state, "quiet");
        EXPECT_FALSE(res.ended);
    }
}

TEST(Status, GatherStatusSurfacesSessionJsonAndLockLiveness)
{
    const TestDir dir("status-liveness");
    TaskList list(dir.file("tasks.db"), [] {
        return Now - 50;
    });
    const std::string asterDir = dir.dir("state/aster");
    const std::string noctiDir = dir.dir("state/nocti");
    const std::string pheeDir = dir.dir("state/phee");
    const std::string vesperDir = dir.dir("state/vesper");
    list.registerBot({"aster", "agy-1", "agy", "worker", "", asterDir, 0, {}, 0, {}});
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", noctiDir, 0, {}, 0, {}});
    list.registerBot({"phee", "claude-2", "claude", "worker", "", pheeDir, 0, {}, 0, {}});
    list.registerBot({"vesper", "agy-2", "agy", "worker", "", vesperDir, 0, {}, 0, {}});

    // Aster: locked, active, discord_next armed, no owed -> quiet.
    SessionState asterSess;
    asterSess.bot = "aster";
    asterSess.active = true;
    asterSess.nextArmed = true;
    asterSess.updatedAt = Now - 10;
    ASSERT_TRUE(writeSessionState(sessionPath(asterDir), asterSess));

    // Nocti: locked, active, 1 owed Discord message -> works.
    SessionState noctiSess;
    noctiSess.bot = "nocti";
    noctiSess.active = true;
    noctiSess.nextArmed = false;
    noctiSess.updatedAt = Now - 20;
    noctiSess.awaited.push_back({111, 222, Now - 20, 5});
    ASSERT_TRUE(writeSessionState(sessionPath(noctiDir), noctiSess));

    // Phee: locked, open question -> waits.
    const Task t = list.add({"fix build", "/pw/workspace", "", "", "", {}, "cli", "", false});
    list.claim(t.id, "phee", "claude-2");
    list.ask(t.id, "phee", "Proceed?", {"yes", "no"});

    // Vesper: unlocked with stale session.json active=true -> gone & ended=true.
    SessionState vesperSess;
    vesperSess.bot = "vesper";
    vesperSess.active = true;
    vesperSess.updatedAt = Now - 5;
    ASSERT_TRUE(writeSessionState(sessionPath(vesperDir), vesperSess));

    StatusSources sources;
    sources.now = Now;
    sources.slots = false;
    sources.prWaits = false;
    sources.sessions = false;
    sources.locked = [&](const std::string& lock) {
        return lock != vesperDir + "/vesper.lock";
    };

    const Json status = gatherStatus(list, sources);
    ASSERT_EQ(status["bots"].size(), 4U);
    EXPECT_EQ(status["bots"][0]["bot"], "aster");
    EXPECT_EQ(status["bots"][0]["liveness"], "quiet");
    EXPECT_FALSE(status["bots"][0]["ended"]);
    EXPECT_TRUE(status["bots"][0]["next_armed"]);
    EXPECT_EQ(status["bots"][0]["owed"], 0);

    EXPECT_EQ(status["bots"][1]["bot"], "nocti");
    EXPECT_EQ(status["bots"][1]["liveness"], "works");
    EXPECT_FALSE(status["bots"][1]["ended"]);
    EXPECT_EQ(status["bots"][1]["owed"], 1);

    EXPECT_EQ(status["bots"][2]["bot"], "phee");
    EXPECT_EQ(status["bots"][2]["liveness"], "waits");
    EXPECT_FALSE(status["bots"][2]["ended"]);

    EXPECT_EQ(status["bots"][3]["bot"], "vesper");
    EXPECT_EQ(status["bots"][3]["liveness"], "gone");
    EXPECT_TRUE(status["bots"][3]["ended"]);

    // statusText treats ended=true as "no session" even when session (flock) is true.
    Json synthetic = status;
    synthetic["bots"][0]["session"] = true;
    synthetic["bots"][0]["ended"] = true;
    synthetic["bots"].push_back({{"bot", "tavi"},
                                 {"agent", "router"},
                                 {"models", "qwen"},
                                 {"routed_today", 0},
                                 {"session", true},
                                 {"ended", true}});
    const std::string rendered = statusText(synthetic, Now);
    EXPECT_NE(rendered.find("aster   -      no session"), std::string::npos) << rendered;
    EXPECT_NE(rendered.find("◆ tavi    no session"), std::string::npos) << rendered;
    EXPECT_EQ(rendered.find("systems   "), std::string::npos);
}

TEST(Status, AttributesSlotHolderBotsAndRendersSystemsBlock)
{
    const TestDir dir("status-sys");
    TaskList list(dir.file("tasks.db"), [] {
        return Now;
    });
    list.registerSystem({"desk", "desk.lan", "desktop", "x86_64", "RTX 4090", 3, {"local"}, "online", "primary"});
    list.registerSystem({"arm-box", "arm.lan", "arm64", "aarch64", "", 1, {}, "busy", "building"});

    StatusSources sources;
    sources.root = "/pw";
    sources.now = Now;
    sources.prWaits = false;
    sources.sessions = false;
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return Json{{"slots",
                         {{{"slot", 1},
                           {"state", "held"},
                           {"pid", 4242},
                           {"holder", "aster: harden-ipc-systems-244"},
                           {"since", Now - 120},
                           {"exclusive", false},
                           {"idle_seconds", 0}}}},
                        {"waiters", {{{"pid", 4300}, {"holder", "phee: task-9"}, {"since", Now - 30}}}}}
                .dump();
        return std::nullopt;
    };

    const Json status = gatherStatus(list, sources);
    ASSERT_EQ(status["slots"].size(), 1U);
    EXPECT_EQ(status["slots"][0]["bot"], "aster");
    ASSERT_EQ(status["waiters"].size(), 1U);
    EXPECT_EQ(status["waiters"][0]["bot"], "phee");
    ASSERT_EQ(status["systems"].size(), 2U);
    EXPECT_EQ(status["systems"][0]["name"], "arm-box");
    EXPECT_EQ(status["systems"][1]["name"], "desk");

    const std::string text = statusText(status, Now);
    EXPECT_NE(text.find("systems   ◔ arm-box"), std::string::npos) << text;
    EXPECT_NE(text.find("● desk"), std::string::npos) << text;
    EXPECT_NE(text.find("RTX 4090"), std::string::npos) << text;
}

TEST(Status, ComputesPacingPerBotAndRendersPacingNotes)
{
    const TestDir dir("status-pacing");
    TaskList list(dir.file("tasks.db"), [] {
        return Now - 50;
    });
    const std::string slowDir = dir.dir("state/nocti");
    const std::string pauseDir = dir.dir("state/phee");
    const std::string normalDir = dir.dir("state/aster");
    list.registerBot({"aster", "agy-1", "agy", "worker", "", normalDir, 0, {}, 0, {}});
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", slowDir, 0, {}, 0, {}});
    list.registerBot({"phee", "claude-2", "claude", "worker", "", pauseDir, 0, {}, 0, {}});

    Usage slowUsage;
    slowUsage.fiveHour = UsageWindow{80.0, Now + 3600, Now - 60};
    ASSERT_TRUE(writeUsage(usagePath(slowDir), slowUsage));

    Usage pauseUsage;
    pauseUsage.context = UsageWindow{90.0, 0, Now - 30};
    ASSERT_TRUE(writeUsage(usagePath(pauseDir), pauseUsage));

    StatusSources sources;
    sources.root = "/pw";
    sources.now = Now;
    sources.prWaits = false;
    sources.sessions = false;
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return R"({"slots":[{"slot":1,"state":"held","holder":"nocti","since":999900},{"slot":2,"state":"free"}],"waiters":[]})";
        return std::nullopt;
    };

    const Json status = gatherStatus(list, sources);
    ASSERT_EQ(status["bots"].size(), 3U);
    EXPECT_EQ(status["bots"][0]["bot"], "aster");
    EXPECT_EQ(status["bots"][0]["pacing"]["level"], "normal");
    EXPECT_EQ(status["bots"][0]["pacing"]["max_subagents"], 3);
    EXPECT_EQ(status["bots"][1]["bot"], "nocti");
    EXPECT_EQ(status["bots"][1]["pacing"]["level"], "slow");
    EXPECT_EQ(status["bots"][1]["pacing"]["max_subagents"], 1);
    EXPECT_EQ(status["bots"][2]["bot"], "phee");
    EXPECT_EQ(status["bots"][2]["pacing"]["level"], "pause");
    EXPECT_EQ(status["bots"][2]["pacing"]["max_subagents"], 0);

    const std::string text = statusText(status, Now);
    EXPECT_NE(text.find("pacing slow (1 subagent)"), std::string::npos) << text;
    EXPECT_NE(text.find("pacing pause"), std::string::npos) << text;

    // When all build slots are held, even an otherwise normal bot enters slow pacing.
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return R"({"slots":[{"slot":1,"state":"held","holder":"nocti","since":999900},{"slot":2,"state":"held","holder":"phee","since":999900}],"waiters":[]})";
        return std::nullopt;
    };
    const Json busyStatus = gatherStatus(list, sources);
    EXPECT_EQ(busyStatus["bots"][0]["pacing"]["level"], "slow");
    EXPECT_EQ(busyStatus["bots"][0]["pacing"]["max_subagents"], 1);
    EXPECT_NE(busyStatus["bots"][0]["pacing"]["reason"].get<std::string>().find("slot"), std::string::npos);
}
