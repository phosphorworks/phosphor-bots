// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Session.h"

#include <gtest/gtest.h>

using Nocti::loadsChannel;

TEST(Session, TheDevelopmentFlagNamesTheBot)
{
    EXPECT_TRUE(loadsChannel({"/opt/claude-code/bin/claude", "--dangerously-load-development-channels", "server:nocti"},
                             "nocti"));
    EXPECT_FALSE(loadsChannel({"/opt/claude-code/bin/claude", "--dangerously-load-development-channels", "server:phee"},
                              "nocti"))
        << "another bot's channel";
}

TEST(Session, SeveralChannelsInOneFlag)
{
    EXPECT_TRUE(loadsChannel({"claude", "--channels", "server:phee", "server:nocti", "--model", "opus"}, "nocti"));
    EXPECT_TRUE(loadsChannel({"claude", "--channels=server:phee,server:nocti"}, "nocti"));
    EXPECT_TRUE(
        loadsChannel({"claude", "--dangerously-load-development-channels", "server:phee server:nocti"}, "nocti"));
    EXPECT_FALSE(loadsChannel({"claude", "--channels", "server:phee", "--resume", "server:nocti"}, "nocti"))
        << "the values end at the next option";
    EXPECT_FALSE(loadsChannel({"claude", "--channels", "server:nocti-two"}, "nocti"));
}

TEST(Session, ClaudeCodeWithoutTheFlag)
{
    EXPECT_FALSE(loadsChannel({"/opt/claude-code/bin/claude", "--dangerously-skip-permissions"}, "nocti"));
    EXPECT_FALSE(loadsChannel({"claude"}, "nocti"));
}

TEST(Session, NothingKnownKeepsTheBot)
{
    EXPECT_TRUE(loadsChannel({}, "nocti")) << "no command line";
    EXPECT_TRUE(loadsChannel({"/usr/bin/node", "cli.js"}, "nocti")) << "not Claude Code itself";
}

TEST(Session, DetectSessionForAntigravityAndActiveOverrides)
{
    using Nocti::detectSession;
    const auto agyPlain = detectSession({"/usr/lib/antigravity-cli/agy"}, "aster");
    EXPECT_FALSE(agyPlain.channel);
    EXPECT_FALSE(agyPlain.pull);
    EXPECT_EQ(agyPlain.harness, "agy");

    const auto agyAgent = detectSession({"/usr/lib/antigravity-cli/agy", "--agent", "aster"}, "aster");
    EXPECT_FALSE(agyAgent.channel);
    EXPECT_TRUE(agyAgent.pull);
    EXPECT_EQ(agyAgent.harness, "agy");

    const auto agyAgentEq = detectSession({"/usr/lib/antigravity-cli/agy", "--agent=aster"}, "aster");
    EXPECT_TRUE(agyAgentEq.pull);

    const auto agyOther = detectSession({"/usr/lib/antigravity-cli/agy", "--agent", "phee"}, "aster");
    EXPECT_FALSE(agyOther.pull);

    const auto agyEnv = detectSession({"/usr/lib/antigravity-cli/agy"}, "aster", "phee, aster");
    EXPECT_FALSE(agyEnv.channel);
    EXPECT_TRUE(agyEnv.pull);

    const auto agyWildcard = detectSession({"/usr/lib/antigravity-cli/agy"}, "aster", "*");
    EXPECT_TRUE(agyWildcard.pull);

    const auto agyForce = detectSession({"/usr/lib/antigravity-cli/agy"}, "aster", "", true);
    EXPECT_TRUE(agyForce.pull);

    const auto claudeChannel = detectSession(
        {"/opt/claude-code/bin/claude", "--dangerously-load-development-channels", "server:aster"}, "aster");
    EXPECT_TRUE(claudeChannel.channel);
    EXPECT_FALSE(claudeChannel.pull);
    EXPECT_EQ(claudeChannel.harness, "claude");

    const auto claudeTask = detectSession({"/opt/claude-code/bin/claude"}, "aster", "aster");
    EXPECT_FALSE(claudeTask.channel);
    EXPECT_TRUE(claudeTask.pull);
    EXPECT_EQ(claudeTask.harness, "claude");

    const auto claudePlain = detectSession({"/opt/claude-code/bin/claude"}, "aster");
    EXPECT_FALSE(claudePlain.channel);
    EXPECT_FALSE(claudePlain.pull);
}

TEST(Session, WorkerSessionDetection)
{
    using Nocti::isWorkerSession;
    using Nocti::taskToolRefusal;
    EXPECT_FALSE(isWorkerSession("", ""));
    EXPECT_FALSE(isWorkerSession("lead", ""));
    EXPECT_TRUE(isWorkerSession("worker", ""));
    EXPECT_TRUE(isWorkerSession("", "T-25"));
    EXPECT_TRUE(isWorkerSession("worker", "T-25"));

    EXPECT_EQ(taskToolRefusal(true, true, "Another session holds Phee."), "");
    EXPECT_EQ(taskToolRefusal(false, true, "This session does not activate Aster."),
              "This session does not activate Aster.");
    EXPECT_EQ(taskToolRefusal(true, false, "Another session holds Phee."), "Another session holds Phee.");
    EXPECT_EQ(taskToolRefusal(false, false, "This session does not activate Phee."),
              "This session does not activate Phee.");
    EXPECT_EQ(taskToolRefusal(true, false, ""), "");
}
