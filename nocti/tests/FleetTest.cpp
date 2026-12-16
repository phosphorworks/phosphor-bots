// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Fleet.h"

#include <gtest/gtest.h>

#include <mutex>

using namespace Nocti;

namespace {

/// Keeps the command lines that a Fleet would start.
struct Recorder
{
    std::mutex mutex;
    std::vector<std::vector<std::string>> calls;

    CommandRunner runner()
    {
        return [this](const std::vector<std::string>& argv) -> std::optional<std::string> {
            const std::lock_guard lock(mutex);
            calls.push_back(argv);
            return std::nullopt; // a failure, which the Fleet ignores
        };
    }
};

} // namespace

TEST(Fleet, ARefreshRunsTheCommandOfAgentFleet)
{
    Recorder recorder;
    Fleet fleet(true, "", recorder.runner());
    fleet.refresh();
    fleet.join();
    ASSERT_EQ(recorder.calls.size(), 1U);
    EXPECT_EQ(recorder.calls[0], (std::vector<std::string>{"aglow", "run", "agent-fleet", "refresh"}));
}

TEST(Fleet, NoRefreshWhenTheSettingIsOff)
{
    Recorder recorder;
    Fleet fleet(false, "7", recorder.runner());
    fleet.refresh();
    fleet.join();
    EXPECT_TRUE(recorder.calls.empty());
}

TEST(Fleet, AReportGoesOnlyFromAPane)
{
    Recorder recorder;
    {
        Fleet outside(true, "", recorder.runner());
        outside.report("working");
    }
    EXPECT_TRUE(recorder.calls.empty());
    {
        Fleet inPane(false, "7", recorder.runner());
        inPane.report("idle");
    }
    ASSERT_EQ(recorder.calls.size(), 1U);
    EXPECT_EQ(recorder.calls[0], (std::vector<std::string>{"aglow", "run", "agent-fleet", "report", "idle"}));
}

TEST(Fleet, ManyCallsAllRun)
{
    Recorder recorder;
    Fleet fleet(true, "", recorder.runner());
    for (int i = 0; i < 50; ++i)
        fleet.refresh();
    fleet.join();
    EXPECT_EQ(recorder.calls.size(), 50U);
}

TEST(Fleet, RunCommandGivesTheOutputOrNothing)
{
    EXPECT_EQ(runCommand({"sh", "-c", "echo hello"}), "hello\n");
    EXPECT_FALSE(runCommand({"sh", "-c", "echo no; exit 3"}));
    EXPECT_FALSE(runCommand({"/nonexistent/program"}));
    EXPECT_FALSE(runCommand({}));
    // A command that takes too long is stopped. Its own output so far is dropped.
    EXPECT_FALSE(runCommand({"sh", "-c", "echo early; sleep 30"}, 1));
    // No terminal input reaches it.
    EXPECT_EQ(runCommand({"sh", "-c", "cat; echo end"}), "end\n");
}
