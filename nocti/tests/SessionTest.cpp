// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Session.h"
#include "TestDir.h"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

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

TEST(Session, AwaitedTracksDeduplicatesClearsAndBoundsEntries)
{
    Nocti::Awaited awaited;
    EXPECT_TRUE(awaited.empty());
    EXPECT_EQ(awaited.count(), 0u);

    awaited.add(50, 1001, 100, 1);
    awaited.add(50, 1002, 101, 2);
    awaited.add(50, 1001, 105, 3); // updates existing entry without duplicating
    EXPECT_EQ(awaited.count(), 2u);
    EXPECT_TRUE(awaited.contains(1001));
    EXPECT_EQ(awaited.items()[0].receivedAt, 105);
    EXPECT_EQ(awaited.items()[0].seq, 3u);

    EXPECT_TRUE(awaited.clear(1001));
    EXPECT_FALSE(awaited.clear(1001));
    EXPECT_EQ(awaited.count(), 1u);
    EXPECT_FALSE(awaited.contains(1001));
    EXPECT_TRUE(awaited.contains(1002));

    awaited.clearAll();
    EXPECT_TRUE(awaited.empty());

    // Bounded storage: inserting more than MaxEntries evicts the oldest entries.
    for (std::size_t i = 1; i <= Nocti::Awaited::MaxEntries + 10; ++i)
        awaited.add(50, 2000 + i, static_cast<std::int64_t>(i), i);
    EXPECT_EQ(awaited.count(), Nocti::Awaited::MaxEntries);
    EXPECT_FALSE(awaited.contains(2001));
    EXPECT_FALSE(awaited.contains(2010));
    EXPECT_TRUE(awaited.contains(2011));
    EXPECT_TRUE(awaited.contains(2000 + Nocti::Awaited::MaxEntries + 10));
}

TEST(Session, SessionStateRoundTripsJsonAndDisk)
{
    TestDir dir("session-state");
    const std::string path = Nocti::sessionPath(dir.path.string());

    Nocti::SessionState state;
    state.bot = "aster";
    state.harness = "agy";
    state.active = true;
    state.lastSeq = 42;
    state.nextArmed = true;
    state.updatedAt = 1700000100;
    state.lastHookEvent = "SessionStart";
    state.lastHookAt = 1700000090;
    state.sessionId = "sess-1";
    state.awaited = {{50, 10001, 1700000095, 41}, {60, 10002, 1700000099, 42}};

    const nlohmann::json serialized = Nocti::toJson(state);
    EXPECT_EQ(serialized["owed"], 2u);
    ASSERT_EQ(serialized["awaited"].size(), 2u);
    EXPECT_EQ(serialized["awaited"][0]["channel"], "50");
    EXPECT_EQ(serialized["awaited"][0]["message"], "10001");

    ASSERT_TRUE(Nocti::writeSessionState(path, state));
    const Nocti::SessionState loaded = Nocti::readSessionState(path);
    EXPECT_EQ(loaded.bot, "aster");
    EXPECT_EQ(loaded.harness, "agy");
    EXPECT_TRUE(loaded.active);
    EXPECT_EQ(loaded.lastSeq, 42u);
    EXPECT_TRUE(loaded.nextArmed);
    EXPECT_EQ(loaded.updatedAt, 1700000100);
    EXPECT_EQ(loaded.lastHookEvent, "SessionStart");
    EXPECT_EQ(loaded.lastHookAt, 1700000090);
    EXPECT_EQ(loaded.sessionId, "sess-1");
    ASSERT_EQ(loaded.awaited.size(), 2u);
    EXPECT_EQ(loaded.awaited[1].channel, 60u);
    EXPECT_EQ(loaded.awaited[1].message, 10002u);
    EXPECT_EQ(loaded.awaited[1].seq, 42u);
}

TEST(Session, HandleSessionHookChecksOwedAnswersAndNextArmedState)
{
    using Json = nlohmann::json;
    const Json idleStop = {{"terminationReason", "NO_TOOL_CALL"},
                           {"fullyIdle", true},
                           {"continuationActive", false},
                           {"session_id", "s1"}};

    // 1. Active with owed answers -> continue naming owed message IDs (even if nextArmed is true).
    Nocti::SessionState state;
    state.bot = "aster";
    state.active = true;
    state.lastSeq = 12;
    state.nextArmed = true;
    state.updatedAt = 1000;
    state.awaited = {{50, 10001, 995, 12}};
    Json decision = Nocti::handleSessionHook(state, idleStop, "Stop", 1050);
    EXPECT_EQ(decision["decision"], "continue");
    EXPECT_NE(decision["reason"].get<std::string>().find("channel 50 message 10001"), std::string::npos);
    EXPECT_EQ(state.lastHookEvent, "Stop");
    EXPECT_EQ(state.lastHookAt, 1050);
    EXPECT_EQ(state.sessionId, "s1");

    // 2. Active, no owed answers, nextArmed is true -> stay idle ({}).
    state.awaited.clear();
    decision = Nocti::handleSessionHook(state, idleStop, "Stop", 1060);
    EXPECT_TRUE(decision.empty());

    // 3. Active, no owed answers, nextArmed is false -> continue reminding discord_next(after=12).
    state.nextArmed = false;
    decision = Nocti::handleSessionHook(state, idleStop, "Stop", 1070);
    EXPECT_EQ(decision["decision"], "continue");
    EXPECT_NE(decision["reason"].get<std::string>().find("discord_next(after=12)"), std::string::npos);

    // 4. Loop guard: continuationActive=true -> {}.
    Json continued = idleStop;
    continued["continuationActive"] = true;
    EXPECT_TRUE(Nocti::handleSessionHook(state, continued, "Stop", 1080).empty());

    // 5. Stale state (> 600s old) -> {}.
    EXPECT_TRUE(Nocti::handleSessionHook(state, idleStop, "Stop", 2000).empty());

    // 6. SessionEnd clears nextArmed and records event without continuing.
    state.nextArmed = true;
    decision = Nocti::handleSessionHook(state, {{"hook_event_name", "SessionEnd"}, {"session_id", "s1"}}, "", 1100);
    EXPECT_TRUE(decision.empty());
    EXPECT_FALSE(state.nextArmed);
    EXPECT_EQ(state.lastHookEvent, "SessionEnd");

    // 7. Antigravity camelCase conversationId, stop_hook_active guard, and >5 owed truncation.
    state.active = true;
    state.updatedAt = 1100;
    state.nextArmed = false;
    state.awaited.clear();
    for (Nocti::Snowflake i = 1; i <= 7; ++i)
        state.awaited.push_back({50, 10000 + i, 1090, i});
    const Json agyStop = {{"terminationReason", "NO_TOOL_CALL"},
                          {"fullyIdle", true},
                          {"continuationActive", false},
                          {"conversationId", "conv-camel-7"}};
    decision = Nocti::handleSessionHook(state, agyStop, "Stop", 1110);
    EXPECT_EQ(state.sessionId, "conv-camel-7");
    EXPECT_EQ(decision["decision"], "continue");
    const std::string reason = decision["reason"].get<std::string>();
    EXPECT_NE(reason.find("7 Discord messages"), std::string::npos);
    EXPECT_NE(reason.find("(+2 more)"), std::string::npos);
    EXPECT_NE(reason.find("discord_post (with reply_to)"), std::string::npos);

    Json stopHookActive = agyStop;
    stopHookActive["stop_hook_active"] = true;
    EXPECT_TRUE(Nocti::handleSessionHook(state, stopHookActive, "Stop", 1120).empty());
}

TEST(Session, SessionLockCreatesSiblingLockFile)
{
    TestDir dir("session-lock");
    {
        Nocti::SessionLock lock(dir.path.string());
        EXPECT_TRUE(std::filesystem::exists(Nocti::sessionLockPath(dir.path.string())));
    }
    // Re-acquiring after RAII release succeeds cleanly.
    Nocti::SessionLock lock2(dir.path.string());
    EXPECT_TRUE(std::filesystem::exists(Nocti::sessionLockPath(dir.path.string())));
}
