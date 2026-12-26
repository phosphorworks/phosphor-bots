// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace Nocti {

/// One usage window of an account, as a session last reported it.
struct UsageWindow
{
    double used = 0; ///< percent, 0 to 100
    std::int64_t resetsAt = 0; ///< Unix seconds; 0 when the session gave none
    std::int64_t at = 0; ///< when this reading was taken
};

/// The last usage values that one session of the bot gave, and when they last changed.
struct SessionReading
{
    std::optional<double> fiveHour; ///< percent
    std::optional<double> sevenDay; ///< percent
    std::int64_t since = 0;
    std::int64_t seen = 0; ///< the last reading, also one with the same values
};

/// A bot's usage file (<state>/<bot>/usage.json): the last reading of each window, and of the context.
struct Usage
{
    std::optional<UsageWindow> fiveHour;
    std::optional<UsageWindow> sevenDay;
    std::optional<UsageWindow> context; ///< the context window of the last session; resetsAt stays 0
    /// By the id of the session; an empty id for a client that gives none. The bot can have several sessions, and
    /// the status line of an idle one repeats its own last answer, not that of the account.
    std::map<std::string, SessionReading> sessions;
};

/// <stateDir>/usage.json.
std::string usagePath(const std::string& stateDir);
/// The file at @p path; an empty Usage when it is missing or is no usage file.
Usage readUsage(const std::string& path);
bool writeUsage(const std::string& path, const Usage& usage);

/// @p before with the windows that Claude Code's status line JSON (@p statusLine) has: `rate_limits.five_hour`
/// and `rate_limits.seven_day` (each `used_percentage` and `resets_at`) and `context_window.used_percentage`.
/// A window that the JSON lacks keeps its last reading, with that reading's time.
Usage withStatusLine(Usage before, const nlohmann::json& statusLine, std::int64_t now);
/// The same for the answer of `agy usage --json`. It takes Claude Code's `rate_limits`, a list under `quotas`,
/// `limits`, or `windows`, or model groups under `command.data.groups[].buckets[]` (or top-level `groups`).
/// Each entry has a window name, `used_percentage` or `remaining_fraction`, and `resets_at` or `reset_time`.
/// Across model groups, each window keeps the highest used percentage. Another shape changes nothing.
Usage withAgyUsage(Usage before, const nlohmann::json& answer, std::int64_t now);

/// Whether @p after has the values of @p before in every window, with readings less than @p seconds newer:
/// then a write of @p after would say nothing new.
bool sameReadings(const Usage& before, const Usage& after, std::int64_t seconds);

/// Whether a reading still says something at @p now: its window did not reset since, and it is not older than
/// @p maxAge seconds.
bool known(const std::optional<UsageWindow>& window, std::int64_t now, std::int64_t maxAge);
/// "62% (4m old)", or "unknown" for a reading that is missing, reset or older than @p maxAge.
std::string windowText(const std::optional<UsageWindow>& window, std::int64_t now, std::int64_t maxAge);

/// How old a reading of each window may be before it counts as unknown.
constexpr std::int64_t FiveHourMaxAge = 5 * 3600;
constexpr std::int64_t SevenDayMaxAge = 24 * 3600;
constexpr std::int64_t ContextMaxAge = 600;

/// At this percentage or more, a window counts as the cause of a rate-limit error.
constexpr double FullWindow = 90.0;
/// At this percentage or more, a quota window enters slow pacing.
constexpr double SlowQuotaPercent = 75.0;
/// Context usage thresholds for slow and pause pacing.
constexpr double ContextSlowPercent = 65.0;
constexpr double ContextPausePercent = 85.0;

/// Dynamic pacing level derived from quota windows, context usage, cooldown state, and build slots.
struct Pacing
{
    std::string level = "normal"; ///< "normal", "slow", or "pause"
    int maxSubagents = 3; ///< 3 for normal, 1 for slow, 0 for pause
    std::string reason; ///< concise cause when level is not normal
};

/// Computes the pacing level at @p now from known readings in @p usage, cooldown state, and build-slot occupancy.
Pacing computePacing(const Usage& usage, std::int64_t now, bool inCooldown = false, int heldSlots = 0,
                     int totalSlots = 0);

nlohmann::json toJson(const Pacing& pacing);

/// When a cooldown that starts at @p now ends, after a rate-limit error: the reset of the window that is
/// full (FullWindow; the later one of two), else the reset of the five-hour window, else @p now plus
/// @p fallback seconds. A reading that is not known() at @p now decides nothing. A seven-day window that is not
/// full decides nothing either: its reset can be days away.
std::int64_t cooldownEnd(const Usage& usage, std::int64_t now, std::int64_t fallback = 3600);

/// Keeps in @p usage what the session @p session read (@p read has only the windows of its JSON). Returns when the
/// values of that session last changed: at that time the account answered it. 0 for a reading with no usage window.
/// Only the percentages count, because a reset time can move with no answer.
std::int64_t noteSession(Usage& usage, const std::string& session, const Usage& read, std::int64_t now);
/// The count of sessions that the file keeps: those with the newest readings.
constexpr std::size_t MaxUsageSessions = 32;

/// Whether a usage window that is known() at @p now is full (FullWindow).
bool anyFull(const Usage& usage, std::int64_t now);

/// "4m", "3h 12m", "2d 4h".
std::string spanText(std::int64_t seconds);

nlohmann::json toJson(const Usage& usage, std::int64_t now);

} // namespace Nocti
