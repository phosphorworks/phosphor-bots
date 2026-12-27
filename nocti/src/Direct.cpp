// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Direct.h"

#include "Files.h"
#include "Time.h"

#include <format>

namespace Nocti {

using Json = nlohmann::json;

DirectPolicy::DirectPolicy(std::chrono::minutes interval, std::string path, Now now)
    : m_interval(interval)
    , m_path(std::move(path))
    , m_now(now ? std::move(now) : Now(unixNow))
{
    load();
}

bool DirectPolicy::needsInterval(const std::optional<Target>& target) const
{
    return !target || target->own || target->level == Level::Allowed || target->level == Level::Agent;
}

std::string DirectPolicy::refusal(const std::optional<Target>& target)
{
    if (target && !target->own) {
        if (target->level == Level::Stranger)
            return "a stranger's message: a draft only";
        if (target->caution && target->level != Level::Owner)
            return "the message hit the pre-harness (a caution): a draft only";
        if (target->dm && !target->ownerDm)
            return "a DM other than the owner's: a draft only";
    }
    if (takesInterval(target)) {
        const std::int64_t next = m_lastInterval + std::chrono::seconds(m_interval).count();
        if (m_lastInterval && m_now() < next)
            return std::format("the interval: the next post of its own may go at {} ({} min)", utcTime(next),
                               m_interval.count());
    }
    return {};
}

int DirectPolicy::left(const std::optional<Target>& /*target*/)
{
    return -1;
}

void DirectPolicy::record(const std::optional<Target>& target)
{
    if (!takesInterval(target))
        return;
    m_lastInterval = m_now();
    save();
}

std::string DirectPolicy::describe(const std::optional<Target>& target)
{
    const std::string refused = refusal(target);
    if (refused.empty()) {
        if (takesInterval(target))
            return std::format("direct now (then once each {} min)", m_interval.count());
        return "direct";
    }
    if (refused.starts_with("the interval"))
        return "direct from " + utcTime(m_lastInterval + std::chrono::seconds(m_interval).count())
            + std::format(" (interval {} min); a draft before", m_interval.count());
    return refused;
}

void DirectPolicy::load()
{
    if (m_path.empty())
        return;
    const auto text = readFile(m_path);
    if (!text)
        return;
    const Json json = Json::parse(*text, nullptr, false);
    if (!json.is_object())
        return;
    m_lastInterval = json.value("last_interval", std::int64_t(0));
}

void DirectPolicy::save() const
{
    if (m_path.empty())
        return;
    writeFileAtomically(m_path, Json{{"last_interval", m_lastInterval}}.dump() + "\n", "nocti");
}

} // namespace Nocti
