// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Usage.h"

#include "Files.h"
#include "Settings.h"
#include "Time.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Nocti {

using Json = nlohmann::json;

namespace {

constexpr int Format = 1;

std::optional<double> numberOf(const Json& object, const char* key)
{
    if (!object.is_object())
        return std::nullopt;
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number())
        return std::nullopt;
    const double value = it->get<double>();
    return std::isfinite(value) ? std::optional(value) : std::nullopt;
}

/// A time as Unix seconds: a number of seconds or of milliseconds, or an ISO 8601 text in UTC.
std::int64_t timeOf(const Json& object, const char* key)
{
    if (!object.is_object())
        return 0;
    const auto it = object.find(key);
    if (it == object.end())
        return 0;
    if (it->is_number()) {
        const double value = it->get<double>();
        if (!std::isfinite(value) || value <= 0)
            return 0;
        // A number past the year 30000 is no time.
        if (value > 1e15)
            return 0;
        return std::int64_t(value > 1e11 ? value / 1000 : value);
    }
    if (it->is_string())
        return Bots::isoSeconds(it->get<std::string>());
    return 0;
}

std::optional<UsageWindow> windowOf(const Json& object, std::int64_t now)
{
    auto used = numberOf(object, "used_percentage");
    if (!used)
        if (const auto remaining = numberOf(object, "remaining_fraction"))
            used = (1.0 - *remaining) * 100.0;
    if (!used)
        return std::nullopt;
    UsageWindow window;
    window.used = std::clamp(*used, 0.0, 100.0);
    window.resetsAt = timeOf(object, "resets_at");
    if (!window.resetsAt)
        window.resetsAt = timeOf(object, "reset_time");
    window.at = now;
    return window;
}

std::optional<UsageWindow> savedWindow(const Json& state, const char* key)
{
    const auto it = state.find(key);
    if (it == state.end() || !it->is_object())
        return std::nullopt;
    const auto used = numberOf(*it, "used");
    if (!used)
        return std::nullopt;
    UsageWindow window;
    window.used = std::clamp(*used, 0.0, 100.0);
    window.resetsAt = timeOf(*it, "resets_at");
    window.at = timeOf(*it, "at");
    return window;
}

Json windowJson(const UsageWindow& window)
{
    return {{"used", window.used}, {"resets_at", window.resetsAt}, {"at", window.at}};
}

} // namespace

std::string usagePath(const std::string& stateDir)
{
    return stateDir + "/usage.json";
}

Usage readUsage(const std::string& path)
{
    Usage usage;
    const auto text = Bots::readFile(path);
    if (!text)
        return usage;
    const Json state = Json::parse(*text, nullptr, false);
    if (!state.is_object() || numberOf(state, "format") != double(Format))
        return usage;
    usage.fiveHour = savedWindow(state, "five_hour");
    usage.sevenDay = savedWindow(state, "seven_day");
    usage.context = savedWindow(state, "context");
    if (const auto sessions = state.find("sessions"); sessions != state.end() && sessions->is_object())
        for (const auto& [id, entry] : sessions->items())
            usage.sessions[id] = {numberOf(entry, "five_hour"), numberOf(entry, "seven_day"), timeOf(entry, "since"),
                                  timeOf(entry, "seen")};
    return usage;
}

bool writeUsage(const std::string& path, const Usage& usage)
{
    Json state = {{"format", Format}};
    if (usage.fiveHour)
        state["five_hour"] = windowJson(*usage.fiveHour);
    if (usage.sevenDay)
        state["seven_day"] = windowJson(*usage.sevenDay);
    if (usage.context)
        state["context"] = windowJson(*usage.context);
    for (const auto& [id, reading] : usage.sessions) {
        Json entry = {{"since", reading.since}, {"seen", reading.seen}};
        if (reading.fiveHour)
            entry["five_hour"] = *reading.fiveHour;
        if (reading.sevenDay)
            entry["seven_day"] = *reading.sevenDay;
        state["sessions"][id] = std::move(entry);
    }
    return Bots::writeFileAtomically(path, state.dump(), "usage");
}

Usage withStatusLine(Usage before, const Json& statusLine, std::int64_t now)
{
    if (!statusLine.is_object())
        return before;
    if (const auto limits = statusLine.find("rate_limits"); limits != statusLine.end() && limits->is_object()) {
        if (const auto it = limits->find("five_hour"); it != limits->end())
            if (const auto window = windowOf(*it, now))
                before.fiveHour = window;
        if (const auto it = limits->find("seven_day"); it != limits->end())
            if (const auto window = windowOf(*it, now))
                before.sevenDay = window;
    }
    if (const auto context = statusLine.find("context_window"); context != statusLine.end())
        if (auto window = windowOf(*context, now)) {
            window->resetsAt = 0;
            before.context = window;
        }
    return before;
}

Usage withAgyUsage(Usage before, const Json& answer, std::int64_t now)
{
    if (!answer.is_object())
        return before;
    const auto limits = answer.find("rate_limits");
    before = withStatusLine(std::move(before), Json{{"rate_limits", limits != answer.end() ? *limits : answer}}, now);
    const auto recordEntry = [now](const Json& entry, std::optional<UsageWindow>& five,
                                   std::optional<UsageWindow>& seven, bool takeMax) {
        const auto window = windowOf(entry, now);
        if (!window || !entry.is_object())
            return;
        std::string name;
        for (const char* key : {"window", "name", "id"})
            if (const auto found = entry.find(key); found != entry.end() && found->is_string() && name.empty())
                name = Bots::lower(found->get<std::string>());
        const auto assign = [takeMax](std::optional<UsageWindow>& target, const UsageWindow& candidate) {
            if (!takeMax || !target || candidate.used > target->used
                || (candidate.used == target->used && target->resetsAt == 0 && candidate.resetsAt > 0))
                target = candidate;
        };
        if (name.find("hour") != std::string::npos || name.find("5h") != std::string::npos)
            assign(five, *window);
        else if (name.find("day") != std::string::npos || name.find("week") != std::string::npos
                 || name.find("7d") != std::string::npos)
            assign(seven, *window);
    };
    for (const char* list : {"quotas", "limits", "windows"}) {
        const auto it = answer.find(list);
        if (it == answer.end() || !it->is_array())
            continue;
        for (const auto& entry : *it)
            recordEntry(entry, before.fiveHour, before.sevenDay, false);
    }
    // `agy usage --json` puts quota buckets under command.data.groups[].buckets[].
    const Json* groups = nullptr;
    if (const auto it = answer.find("groups"); it != answer.end() && it->is_array()) {
        groups = &*it;
    } else if (const auto cmd = answer.find("command"); cmd != answer.end() && cmd->is_object()) {
        if (const auto data = cmd->find("data"); data != cmd->end() && data->is_object())
            if (const auto nested = data->find("groups"); nested != data->end() && nested->is_array())
                groups = &*nested;
    }
    if (groups) {
        std::optional<UsageWindow> five;
        std::optional<UsageWindow> seven;
        for (const auto& group : *groups) {
            if (!group.is_object())
                continue;
            const auto buckets = group.find("buckets");
            if (buckets == group.end() || !buckets->is_array())
                continue;
            for (const auto& bucket : *buckets)
                recordEntry(bucket, five, seven, true);
        }
        if (five)
            before.fiveHour = five;
        if (seven)
            before.sevenDay = seven;
    }
    return before;
}

bool sameReadings(const Usage& before, const Usage& after, std::int64_t seconds)
{
    const auto same = [seconds](const std::optional<UsageWindow>& a, const std::optional<UsageWindow>& b) {
        if (!a || !b)
            return !a && !b;
        return a->used == b->used && a->resetsAt == b->resetsAt && b->at - a->at < seconds;
    };
    return same(before.fiveHour, after.fiveHour) && same(before.sevenDay, after.sevenDay)
        && same(before.context, after.context);
}

bool known(const std::optional<UsageWindow>& window, std::int64_t now, std::int64_t maxAge)
{
    if (!window || now - window->at > maxAge)
        return false;
    return window->resetsAt == 0 || window->resetsAt > now;
}

std::string spanText(std::int64_t seconds)
{
    seconds = std::max<std::int64_t>(seconds, 0);
    if (seconds < 60)
        return std::format("{}s", seconds);
    if (seconds < 3600)
        return std::format("{}m", seconds / 60);
    if (seconds < 86400)
        return std::format("{}h {}m", seconds / 3600, seconds % 3600 / 60);
    return std::format("{}d {}h", seconds / 86400, seconds % 86400 / 3600);
}

std::string windowText(const std::optional<UsageWindow>& window, std::int64_t now, std::int64_t maxAge)
{
    if (!known(window, now, maxAge))
        return "unknown";
    return std::format("{:.0f}% ({} old)", window->used, spanText(now - window->at));
}

std::int64_t cooldownEnd(const Usage& usage, std::int64_t now, std::int64_t fallback)
{
    // The reset of a known window, or 0.
    const auto resetOf = [now](const std::optional<UsageWindow>& window, std::int64_t maxAge) {
        return known(window, now, maxAge) ? window->resetsAt : 0;
    };
    const std::int64_t fiveHour = resetOf(usage.fiveHour, FiveHourMaxAge);
    const std::int64_t sevenDay = resetOf(usage.sevenDay, SevenDayMaxAge);
    std::int64_t full = 0;
    if (fiveHour && usage.fiveHour->used >= FullWindow)
        full = fiveHour;
    if (sevenDay && usage.sevenDay->used >= FullWindow)
        full = std::max(full, sevenDay);
    return full ? full : fiveHour ? fiveHour : now + fallback;
}

std::int64_t noteSession(Usage& usage, const std::string& session, const Usage& read, std::int64_t now)
{
    if (!read.fiveHour && !read.sevenDay)
        return 0;
    SessionReading& kept = usage.sessions[session];
    const auto take = [&](std::optional<double>& value, const std::optional<UsageWindow>& window) {
        if (!window || value == window->used)
            return;
        value = window->used;
        kept.since = now;
    };
    take(kept.fiveHour, read.fiveHour);
    take(kept.sevenDay, read.sevenDay);
    kept.seen = now;
    const std::int64_t since = kept.since;
    while (usage.sessions.size() > MaxUsageSessions)
        usage.sessions.erase(
            std::min_element(usage.sessions.begin(), usage.sessions.end(), [](const auto& a, const auto& b) {
                return a.second.seen < b.second.seen;
            }));
    return since;
}

bool anyFull(const Usage& usage, std::int64_t now)
{
    const auto full = [now](const std::optional<UsageWindow>& window, std::int64_t maxAge) {
        return known(window, now, maxAge) && window->used >= FullWindow;
    };
    return full(usage.fiveHour, FiveHourMaxAge) || full(usage.sevenDay, SevenDayMaxAge);
}

Pacing computePacing(const Usage& usage, std::int64_t now, bool inCooldown, int heldSlots, int totalSlots)
{
    const auto usedOf = [now](const std::optional<UsageWindow>& window, std::int64_t maxAge) -> std::optional<double> {
        if (!known(window, now, maxAge) || !std::isfinite(window->used))
            return std::nullopt;
        return std::clamp(window->used, 0.0, 100.0);
    };
    const auto five = usedOf(usage.fiveHour, FiveHourMaxAge);
    const auto seven = usedOf(usage.sevenDay, SevenDayMaxAge);
    const auto ctx = usedOf(usage.context, ContextMaxAge);

    if (inCooldown)
        return {"pause", 0, "cooldown active"};
    if (five && *five >= FullWindow)
        return {"pause", 0, std::format("5h quota at {:.0f}%", *five)};
    if (seven && *seven >= FullWindow)
        return {"pause", 0, std::format("7d quota at {:.0f}%", *seven)};
    if (ctx && *ctx >= ContextPausePercent)
        return {"pause", 0, std::format("context at {:.0f}%", *ctx)};

    if (five && *five >= SlowQuotaPercent)
        return {"slow", 1, std::format("5h quota at {:.0f}%", *five)};
    if (seven && *seven >= SlowQuotaPercent)
        return {"slow", 1, std::format("7d quota at {:.0f}%", *seven)};
    if (ctx && *ctx >= ContextSlowPercent)
        return {"slow", 1, std::format("context at {:.0f}%", *ctx)};
    if (totalSlots > 0 && heldSlots >= totalSlots)
        return {"slow", 1, std::format("all {} build slots held", totalSlots)};

    return {};
}

Json toJson(const Pacing& pacing)
{
    return {{"level", pacing.level}, {"max_subagents", pacing.maxSubagents}, {"reason", pacing.reason}};
}

Json toJson(const Usage& usage, std::int64_t now)
{
    const auto one = [now](const std::optional<UsageWindow>& window, std::int64_t maxAge) -> Json {
        if (!known(window, now, maxAge))
            return nullptr;
        return {{"used", window->used}, {"resets_at", window->resetsAt}, {"age", now - window->at}};
    };
    return {{"five_hour", one(usage.fiveHour, FiveHourMaxAge)},
            {"seven_day", one(usage.sevenDay, SevenDayMaxAge)},
            {"context", one(usage.context, ContextMaxAge)}};
}

} // namespace Nocti
