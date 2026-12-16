// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Makes the task list that the test of the `bots` package reads (afterglow/tests/package_test.py):
//
//   nocti_package_fixture DIR ROOT
//
// DIR gets tasks.db and the state folders of the bots. ROOT is the folder of the repositories of the test.
// The list has a router, two bots, a task that a bot works on, with three questions, and two open tasks. Only Tasks.cpp
// writes a task list, so the test makes its list through it, not with SQL.

#include "Tasks.h"
#include "Time.h"
#include "Usage.h"

#include <filesystem>
#include <fstream>
#include <iostream>

using namespace Nocti;

int main(int argc, char** argv)
{
    if (argc != 3) {
        std::cerr << "usage: nocti_package_fixture DIR ROOT\n";
        return 2;
    }
    try {
        const std::string dir = argv[1];
        const std::string root = argv[2];
        const std::int64_t now = Bots::unixNow();
        for (const char* bot : {"tavi", "nocti", "phee", "aster"})
            std::filesystem::create_directories(dir + "/state/" + bot);
        TaskList list(dir + "/tasks.db");
        list.registerBot({"tavi", "", "router", "lead", "", dir + "/state/tavi", 0, {}, 0, {}});
        list.registerBot({"nocti", "claude-1", "claude", "worker", "", dir + "/state/nocti", 0, {}, 0, {}});
        list.registerBot({"phee", "claude-2", "claude", "worker", "", dir + "/state/phee", 0, {}, 0, {}});
        list.registerBot({"aster", "agy", "agy", "worker", "", dir + "/state/aster", 0, {}, 0, {}});
        std::ofstream(dir + "/state/tavi/router.json")
            << nlohmann::json{{"format", 1},         {"bot", "tavi"},          {"model", "qwen3-route:8b"},
                              {"since", now - 3600}, {"updated", now},         {"messages", 40},
                              {"model_answers", 30}, {"model_seconds", 0.061}, {"handed", 12}}
                   .dump();
        Usage usage;
        usage.fiveHour = UsageWindow{62, now + 5000, now - 240};
        usage.sevenDay = UsageWindow{40, now + 90000, now - 240};
        writeUsage(usagePath(dir + "/state/nocti"), usage);

        NewTask routed;
        routed.request = "check the OBS rebuild of 3.6.2";
        routed.directory = root + "/.worktrees/obs-check/packaging";
        routed.size = "small";
        routed.routeStep = "model";
        routed.routeProbability = 0.93;
        routed.source = "tavi";
        list.add(routed); // T-1
        list.claim(1, "nocti", "claude-1");
        TaskChange change;
        change.state = "working";
        change.progress = "reads the build log";
        change.prs = {"packaging#70"};
        list.update(1, "nocti", change);
        list.ask(1, "nocti", "which branch is the base?", {"main", "v3.6"});
        list.ask(1, "nocti", "which name has the option?", {});
        list.ask(1, "nocti", "does the old name stay?", {"yes", "no"});
        list.add({"a second task", "", "", "", "", {}, "cli", "", false}); // T-2
        list.add({"a third task", "", "", "", "", {}, "cli", "", false}); // T-3
        list.notice("route", "the model of the route gives no answer", 0, {}, "model-down");
    } catch (const std::exception& problem) {
        std::cerr << "nocti_package_fixture: " << problem.what() << "\n";
        return 1;
    }
    return 0;
}
