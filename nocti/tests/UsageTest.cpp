// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Usage.h"

#include "TestDir.h"

#include <gtest/gtest.h>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

/// Claude Code's status line input, as its documentation gives it.
const Json StatusLine = Json::parse(R"({
    "model": {"display_name": "Opus"},
    "context_window": {"used_percentage": 41.5},
    "rate_limits": {
        "five_hour": {"used_percentage": 62, "resets_at": 20000},
        "seven_day": {"used_percentage": 31.4, "resets_at": 500000}
    }
})");

} // namespace

TEST(Usage, TheStatusLineGivesBothWindowsAndTheContext)
{
    const Usage usage = withStatusLine({}, StatusLine, 10000);
    ASSERT_TRUE(usage.fiveHour && usage.sevenDay && usage.context);
    EXPECT_DOUBLE_EQ(usage.fiveHour->used, 62);
    EXPECT_EQ(usage.fiveHour->resetsAt, 20000);
    EXPECT_EQ(usage.fiveHour->at, 10000);
    EXPECT_DOUBLE_EQ(usage.sevenDay->used, 31.4);
    EXPECT_DOUBLE_EQ(usage.context->used, 41.5);
}

TEST(Usage, AMissingWindowKeepsItsLastReading)
{
    Usage usage = withStatusLine({}, StatusLine, 10000);
    Json later = StatusLine;
    later["rate_limits"].erase("seven_day");
    later["rate_limits"]["five_hour"]["used_percentage"] = 70;
    usage = withStatusLine(usage, later, 10500);
    EXPECT_DOUBLE_EQ(usage.fiveHour->used, 70);
    EXPECT_EQ(usage.fiveHour->at, 10500);
    EXPECT_DOUBLE_EQ(usage.sevenDay->used, 31.4);
    EXPECT_EQ(usage.sevenDay->at, 10000); // its age shows
    // No rate_limits at all (before the first answer, or no subscription): nothing changes.
    usage = withStatusLine(usage, Json{{"model", "x"}}, 11000);
    EXPECT_EQ(usage.fiveHour->at, 10500);
    EXPECT_FALSE(withStatusLine({}, Json{{"rate_limits", {{"five_hour", {{"used_percentage", "many"}}}}}}, 1).fiveHour);
    EXPECT_FALSE(withStatusLine({}, Json::array(), 1).fiveHour);
}

TEST(Usage, ASessionCanGiveOneWindowOnly)
{
    // What a session of a subscription account gave: no five_hour window, and a whole number for the context.
    const Json line = Json::parse(R"({
        "context_window": {"context_window_size": 200000, "used_percentage": 12},
        "rate_limits": {"seven_day": {"used_percentage": 86, "resets_at": 1797699600}}
    })");
    const Usage usage = withStatusLine({}, line, 1797600000);
    EXPECT_FALSE(usage.fiveHour);
    ASSERT_TRUE(usage.sevenDay && usage.context);
    EXPECT_DOUBLE_EQ(usage.sevenDay->used, 86);
    EXPECT_EQ(usage.sevenDay->resetsAt, 1797699600);
    EXPECT_DOUBLE_EQ(usage.context->used, 12);
    EXPECT_EQ(windowText(usage.fiveHour, 1797600000, FiveHourMaxAge), "unknown");
    // A full seven-day window alone decides the end of a cooldown.
    Usage full = usage;
    full.sevenDay->used = 100;
    EXPECT_EQ(cooldownEnd(full, 1797600000), 1797699600);
}

TEST(Usage, AnOldOrResetReadingIsUnknown)
{
    const Usage usage = withStatusLine({}, StatusLine, 10000);
    EXPECT_EQ(windowText(usage.fiveHour, 10240, FiveHourMaxAge), "62% (4m old)");
    EXPECT_EQ(windowText(usage.fiveHour, 20001, FiveHourMaxAge), "unknown"); // the window reset
    EXPECT_EQ(windowText(usage.sevenDay, 10000 + SevenDayMaxAge + 1, SevenDayMaxAge), "unknown"); // too old
    EXPECT_EQ(windowText(std::nullopt, 10000, FiveHourMaxAge), "unknown");
    const Json json = toJson(usage, 20001);
    EXPECT_TRUE(json["five_hour"].is_null());
    EXPECT_EQ(json["seven_day"]["age"], 10001);
}

TEST(Usage, TheFileKeepsTheReadings)
{
    const TestDir dir("usage");
    const std::string path = usagePath(dir.path.string());
    EXPECT_FALSE(readUsage(path).fiveHour);
    Usage usage = withStatusLine({}, StatusLine, 10000);
    usage.sevenDay.reset();
    ASSERT_TRUE(writeUsage(path, usage));
    const Usage read = readUsage(path);
    ASSERT_TRUE(read.fiveHour);
    EXPECT_DOUBLE_EQ(read.fiveHour->used, 62);
    EXPECT_EQ(read.fiveHour->resetsAt, 20000);
    EXPECT_FALSE(read.sevenDay);
    dir.write("usage.json", "not json");
    EXPECT_FALSE(readUsage(path).fiveHour);
}

TEST(Usage, TimesComeAsSecondsMillisecondsOrText)
{
    Json line = StatusLine;
    line["rate_limits"]["five_hour"]["resets_at"] = 1800000000000.0;
    line["rate_limits"]["seven_day"]["resets_at"] = "2026-12-20T00:00:00Z";
    const Usage usage = withStatusLine({}, line, 10000);
    EXPECT_EQ(usage.fiveHour->resetsAt, 1800000000);
    EXPECT_EQ(usage.sevenDay->resetsAt, 1797724800); // 2026-12-20 00:00 UTC
}

TEST(Usage, AgyUsageTakesAListOfWindows)
{
    // The field names of `agy usage --json` are not documented: these are the shapes the reader takes.
    const Json answer = {{"quotas",
                          {{{"name", "5-hour"}, {"remaining_fraction", 0.25}, {"reset_time", 20000}},
                           {{"name", "weekly"}, {"used_percentage", 12}, {"resets_at", 500000}}}}};
    const Usage usage = withAgyUsage({}, answer, 10000);
    ASSERT_TRUE(usage.fiveHour && usage.sevenDay);
    EXPECT_DOUBLE_EQ(usage.fiveHour->used, 75);
    EXPECT_EQ(usage.fiveHour->resetsAt, 20000);
    EXPECT_DOUBLE_EQ(usage.sevenDay->used, 12);
    EXPECT_DOUBLE_EQ(withAgyUsage({}, StatusLine, 1).fiveHour->used, 62);
    // Another shape changes nothing.
    EXPECT_FALSE(withAgyUsage({}, Json{{"plan", "pro"}}, 1).fiveHour);
}

TEST(Usage, AgyUsageReadsCommandDataGroupsAndPicksTheHigherUsage)
{
    const Json answer = Json::parse(R"({
        "status": "SUCCESS",
        "command": {
            "name": "usage",
            "data": {
                "groups": [
                    {
                        "name": "Gemini Models",
                        "buckets": [
                            {"id": "gemini-weekly", "name": "Weekly Limit Remaining", "window": "weekly",
                             "remaining_fraction": 0.92, "reset_time": "2026-12-28T18:27:00Z"},
                            {"id": "gemini-5h", "name": "Five Hour Limit Remaining", "window": "5h",
                             "remaining_fraction": 0.75, "reset_time": "2026-12-21T23:27:00Z"}
                        ]
                    },
                    {
                        "name": "Claude and GPT models",
                        "buckets": [
                            {"id": "3p-weekly", "name": "Weekly Limit Remaining", "window": "weekly",
                             "remaining_fraction": 1},
                            {"id": "3p-5h", "name": "Five Hour Limit Remaining", "window": "5h",
                             "remaining_fraction": 0.6, "reset_time": "2026-12-21T22:00:00Z"}
                        ]
                    }
                ]
            }
        }
    })");
    const Usage before = withStatusLine({}, StatusLine, 9000);
    const Usage usage = withAgyUsage(before, answer, 10000);
    ASSERT_TRUE(usage.fiveHour && usage.sevenDay);
    // Second group has higher 5h usage (40% vs 25%), first group has higher 7d usage (8% vs 0%).
    EXPECT_NEAR(usage.fiveHour->used, 40.0, 1e-9);
    EXPECT_EQ(usage.fiveHour->resetsAt, 1797890400);
    EXPECT_EQ(usage.fiveHour->at, 10000);
    EXPECT_NEAR(usage.sevenDay->used, 8.0, 1e-9);
    EXPECT_EQ(usage.sevenDay->resetsAt, 1798482420);
    EXPECT_EQ(usage.sevenDay->at, 10000);

    // Top-level groups and equal-usage reset_time preference.
    const Json topGroups = Json::parse(R"({
        "groups": [
            {"buckets": [{"window": "5h", "remaining_fraction": 1}]},
            {"buckets": [{"window": "5h", "remaining_fraction": 1, "reset_time": 20000}]}
        ]
    })");
    const Usage tied = withAgyUsage({}, topGroups, 10000);
    ASSERT_TRUE(tied.fiveHour);
    EXPECT_NEAR(tied.fiveHour->used, 0.0, 1e-9);
    EXPECT_EQ(tied.fiveHour->resetsAt, 20000);
}

TEST(Usage, ACooldownEndsWhenTheFullWindowResets)
{
    Usage usage = withStatusLine({}, StatusLine, 10000);
    // No window is full: the next reset.
    EXPECT_EQ(cooldownEnd(usage, 10000), 20000);
    usage.sevenDay->used = 100;
    EXPECT_EQ(cooldownEnd(usage, 10000), 500000);
    usage.fiveHour->used = 97;
    EXPECT_EQ(cooldownEnd(usage, 10000), 500000); // the later one of two full windows
    usage.sevenDay->used = 20;
    EXPECT_EQ(cooldownEnd(usage, 10000), 20000);
    // A reading that is too old says nothing, also when its window did not reset yet.
    usage.sevenDay = UsageWindow{99, 900000, 10000};
    EXPECT_EQ(cooldownEnd(usage, 10000 + 2 * 86400), 10000 + 2 * 86400 + 3600);
    // The reset of a seven-day window that is not full can be days away: the fallback.
    Usage week;
    week.sevenDay = UsageWindow{18, 500000, 10000};
    EXPECT_EQ(cooldownEnd(week, 10000), 13600);
    // A reset in the past, or no reading: the fallback.
    EXPECT_EQ(cooldownEnd(usage, 600000), 603600);
    EXPECT_EQ(cooldownEnd({}, 100, 900), 1000);
}

TEST(Usage, Spans)
{
    EXPECT_EQ(spanText(45), "45s");
    EXPECT_EQ(spanText(100), "1m");
    EXPECT_EQ(spanText(3 * 3600 + 12 * 60), "3h 12m");
    EXPECT_EQ(spanText(2 * 86400 + 4 * 3600), "2d 4h");
    EXPECT_EQ(spanText(-5), "0s");
}

TEST(Usage, ANewPercentageOfASessionIsAnAnswer)
{
    const auto read = [](double used, std::int64_t resetsAt = 1798304400) {
        Usage usage;
        usage.sevenDay = UsageWindow{used, resetsAt, 0};
        return usage;
    };
    Usage usage;
    EXPECT_EQ(noteSession(usage, "a", {}, 100), 0) << "no usage window";
    EXPECT_TRUE(usage.sessions.empty());
    EXPECT_EQ(noteSession(usage, "a", read(85), 100), 100);
    EXPECT_EQ(noteSession(usage, "b", read(99), 200), 200);
    // The idle session repeats its own value, also with another reset time.
    EXPECT_EQ(noteSession(usage, "a", read(85), 300), 100);
    EXPECT_EQ(noteSession(usage, "a", read(85, 1798304401), 300), 100);
    EXPECT_EQ(noteSession(usage, "b", read(18), 400), 400);
    // The file keeps the sessions.
    const TestDir dir("usage");
    ASSERT_TRUE(writeUsage(dir.file("usage.json"), usage));
    Usage kept = readUsage(dir.file("usage.json"));
    EXPECT_EQ(noteSession(kept, "a", read(85), 500), 100);
    EXPECT_EQ(noteSession(kept, "b", read(18), 500), 400);
    for (int i = 0; i < 50; ++i)
        noteSession(kept, std::to_string(i), read(1), 1000 + i);
    EXPECT_EQ(kept.sessions.size(), MaxUsageSessions);
    EXPECT_TRUE(kept.sessions.contains("49"));
    EXPECT_FALSE(kept.sessions.contains("a"));
    // An old session that still shows its status line stays.
    noteSession(kept, "49", read(1), 5000);
    for (int i = 100; i < 131; ++i)
        noteSession(kept, std::to_string(i), read(1), 2000 + i);
    EXPECT_EQ(noteSession(kept, "49", read(1), 6000), 1049);
}

TEST(Usage, OnlyAKnownWindowIsFull)
{
    Usage usage;
    EXPECT_FALSE(anyFull(usage, 10000));
    usage.sevenDay = UsageWindow{18, 500000, 10000};
    usage.fiveHour = UsageWindow{90, 900000, 10000};
    EXPECT_TRUE(anyFull(usage, 10000));
    EXPECT_FALSE(anyFull(usage, 10000 + FiveHourMaxAge + 1)) << "too old";
}

TEST(Usage, ComputePacingCoversThresholdsCooldownSlotsAndStaleReadings)
{
    constexpr std::int64_t Now = 100000;

    // Empty usage -> normal, 3 subagents, empty reason.
    {
        const Pacing p = computePacing({}, Now);
        EXPECT_EQ(p.level, "normal");
        EXPECT_EQ(p.maxSubagents, 3);
        EXPECT_TRUE(p.reason.empty());
        EXPECT_EQ(toJson(p), (Json{{"level", "normal"}, {"max_subagents", 3}, {"reason", ""}}));
    }

    // Below all thresholds -> normal.
    {
        Usage u;
        u.fiveHour = UsageWindow{74.9, Now + 3600, Now - 60};
        u.sevenDay = UsageWindow{74.9, Now + 86400, Now - 60};
        u.context = UsageWindow{64.9, 0, Now - 60};
        const Pacing p = computePacing(u, Now, false, 1, 2);
        EXPECT_EQ(p.level, "normal");
        EXPECT_EQ(p.maxSubagents, 3);
        EXPECT_TRUE(p.reason.empty());
    }

    // Slow from 5h quota >= 75%.
    {
        Usage u;
        u.fiveHour = UsageWindow{SlowQuotaPercent, Now + 3600, Now - 60};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "slow");
        EXPECT_EQ(p.maxSubagents, 1);
        EXPECT_NE(p.reason.find("5h"), std::string::npos);
        const Json j = toJson(p);
        EXPECT_EQ(j["level"], "slow");
        EXPECT_EQ(j["max_subagents"], 1);
        EXPECT_EQ(j["reason"], p.reason);
    }

    // Slow from 7d quota >= 75%.
    {
        Usage u;
        u.sevenDay = UsageWindow{82.0, Now + 86400, Now - 60};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "slow");
        EXPECT_EQ(p.maxSubagents, 1);
        EXPECT_NE(p.reason.find("7d"), std::string::npos);
    }

    // Slow from context >= 65%.
    {
        Usage u;
        u.context = UsageWindow{ContextSlowPercent, 0, Now - 30};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "slow");
        EXPECT_EQ(p.maxSubagents, 1);
        EXPECT_NE(p.reason.find("context"), std::string::npos);
    }

    // Slow from all build slots held.
    {
        const Pacing p = computePacing({}, Now, false, 3, 3);
        EXPECT_EQ(p.level, "slow");
        EXPECT_EQ(p.maxSubagents, 1);
        EXPECT_NE(p.reason.find("slot"), std::string::npos);
    }

    // Pause from cooldown even with empty usage.
    {
        const Pacing p = computePacing({}, Now, true, 0, 3);
        EXPECT_EQ(p.level, "pause");
        EXPECT_EQ(p.maxSubagents, 0);
        EXPECT_NE(p.reason.find("cooldown"), std::string::npos);
    }

    // Pause from 5h quota >= 90%.
    {
        Usage u;
        u.fiveHour = UsageWindow{FullWindow, Now + 3600, Now - 60};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "pause");
        EXPECT_EQ(p.maxSubagents, 0);
        EXPECT_NE(p.reason.find("5h"), std::string::npos);
    }

    // Pause from 7d quota >= 90%.
    {
        Usage u;
        u.sevenDay = UsageWindow{95.0, Now + 86400, Now - 60};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "pause");
        EXPECT_EQ(p.maxSubagents, 0);
        EXPECT_NE(p.reason.find("7d"), std::string::npos);
    }

    // Pause from context >= 85%.
    {
        Usage u;
        u.context = UsageWindow{ContextPausePercent, 0, Now - 30};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "pause");
        EXPECT_EQ(p.maxSubagents, 0);
        EXPECT_NE(p.reason.find("context"), std::string::npos);
    }

    // Stale readings past max age do not trigger slow or pause.
    {
        Usage u;
        u.fiveHour = UsageWindow{99.0, Now + 3600, Now - FiveHourMaxAge - 1};
        u.sevenDay = UsageWindow{99.0, Now + 86400, Now - SevenDayMaxAge - 1};
        u.context = UsageWindow{99.0, 0, Now - ContextMaxAge - 1};
        const Pacing p = computePacing(u, Now);
        EXPECT_EQ(p.level, "normal");
        EXPECT_EQ(p.maxSubagents, 3);
        EXPECT_TRUE(p.reason.empty());
    }
}
