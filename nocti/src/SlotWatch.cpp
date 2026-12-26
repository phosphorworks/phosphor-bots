// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SlotWatch.h"

#include "Config.h"
#include "Status.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <vector>

namespace Nocti {

using Json = nlohmann::json;

namespace {

/// A whole number of @p object. Another value, and a number that no time or id can be, is 0.
std::int64_t number(const Json& object, const char* key)
{
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number())
        return 0;
    const double value = it->get<double>();
    return std::isfinite(value) && std::abs(value) < 1e15 ? std::int64_t(value) : 0;
}

std::string text(const Json& object, const char* key)
{
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string commandOf(const Json& slot)
{
    std::string out;
    if (const auto it = slot.find("command"); it != slot.end() && it->is_array())
        for (const auto& word : *it)
            if (word.is_string())
                out += (out.empty() ? "" : " ") + word.get<std::string>();
    return cutLine(out, 80);
}

std::vector<std::string> openSlotKeys(TaskList& list)
{
    std::vector<std::string> keys;
    for (const auto& notice : list.notices(200))
        if (notice.kind == "slot")
            keys.push_back(notice.key);
    std::sort(keys.begin(), keys.end());
    return keys;
}

} // namespace

std::string slotHolderBot(std::string_view holder)
{
    while (!holder.empty() && (holder.front() == ' ' || holder.front() == '\t'))
        holder.remove_prefix(1);
    if (holder.empty())
        return {};
    const auto sep = holder.find_first_of(":/ \t");
    std::string token(holder.substr(0, sep));
    return validBot(token) ? token : std::string();
}

std::optional<SlotKey> parseSlotKey(const std::string& key)
{
    if (!key.starts_with("slot:"))
        return std::nullopt;
    std::int64_t parts[3] = {0, 0, 0};
    const char* at = key.data() + 5;
    const char* const end = key.data() + key.size();
    for (int i = 0; i < 3; ++i) {
        const auto [next, error] = std::from_chars(at, end, parts[i]);
        if (error != std::errc() || parts[i] < 0)
            return std::nullopt;
        at = next;
        if (i < 2) {
            if (at == end || *at != ':')
                return std::nullopt;
            ++at;
        }
    }
    if (at != end || parts[0] > 1000)
        return std::nullopt;
    return SlotKey{int(parts[0]), parts[1], parts[2]};
}

bool watchSlots(TaskList& list, const CommandRunner& run, const std::string& root, std::int64_t now)
{
    const auto before = openSlotKeys(list);
    // Only a stored `off` turns it off: another value that a hand wrote counts as the default.
    if (list.setting("slot-ask") == "off") {
        list.closeNotices("slot", {});
        return !before.empty();
    }
    if (root.empty() || !run)
        return false;
    const auto answer = run({root + "/workspace/tools/run-slot", "--status", "--json"});
    if (!answer)
        return false;
    const Json status = Json::parse(*answer, nullptr, false);
    if (!status.is_object() || !status.contains("slots") || !status["slots"].is_array())
        return false;
    struct Held
    {
        std::string key;
        std::string text;
        std::string bot;
    };
    std::vector<Held> held;
    std::vector<std::string> keys;
    for (const auto& slot : status["slots"]) {
        if (!slot.is_object() || text(slot, "state") != "held")
            continue;
        const std::int64_t since = number(slot, "since");
        if (since <= 0 || now - since <= SlotAskAfter)
            continue;
        Held one;
        one.key = std::format("slot:{}:{}:{}", number(slot, "slot"), number(slot, "pid"), number(slot, "pid_start"));
        const std::string holder = text(slot, "holder");
        // RUN_SLOT_HOLDER of a bot's sessions is the bot ID, or "<bot>: <worktree>": attribute the notice to that bot.
        if (const std::string botId = slotHolderBot(holder); !botId.empty() && list.bot(botId))
            one.bot = botId;
        one.text = std::format("slot {}: {} holds it for over {} minutes, since {}: {}", number(slot, "slot"),
                               holder.empty() ? "a run with no name" : holder, SlotAskAfter / 60, clockText(since),
                               commandOf(slot));
        keys.push_back(one.key);
        held.push_back(std::move(one));
    }
    list.closeNotices("slot", keys);
    for (const auto& one : held)
        list.notice("slot", one.text, 0, one.bot, one.key);
    return openSlotKeys(list) != before;
}

} // namespace Nocti
