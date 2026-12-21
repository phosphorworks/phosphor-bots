// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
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

/// A bot's usage file (<state>/<bot>/usage.json): the last reading of each window, and of the context.
struct Usage
{
    std::optional<UsageWindow> fiveHour;
    std::optional<UsageWindow> sevenDay;
    std::optional<UsageWindow> context; ///< the context window of the last session; resetsAt stays 0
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

/// When a cooldown that starts at @p now ends, after a rate-limit error: the reset of the window that is
/// full (90 percent or more; the later one of two), else the next reset that the file knows, else @p now plus
/// @p fallback seconds.
std::int64_t cooldownEnd(const Usage& usage, std::int64_t now, std::int64_t fallback = 3600);

/// "4m", "3h 12m", "2d 4h".
std::string spanText(std::int64_t seconds);

nlohmann::json toJson(const Usage& usage, std::int64_t now);

} // namespace Nocti
