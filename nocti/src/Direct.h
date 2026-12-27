// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Common.h"
#include "People.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace Nocti {

/// The message a direct post would answer, as the policy weighs it.
struct Target
{
    Snowflake message = 0;
    Snowflake author = 0;
    Level level = Level::Stranger;
    bool own = false; ///< one of Nocti's own messages
    bool caution = false; ///< the pre-harness gave it a caution
    bool dm = false; ///< in a DM channel
    bool ownerDm = false; ///< in the owner's DM with Nocti
};

/// When a post may go out with no draft:
///
/// | It answers | It goes direct |
/// | --- | --- |
/// | the owner | always (in DMs, only in his) |
/// | someone he trusts | always |
/// | someone he allowed, an agent, or nothing (a post of its own), or Nocti's own message | always by default, or once
/// an interval when NOCTI_DIRECT_MINUTES > 0 | | a stranger, or a message with a caution | never: a draft |
///
/// What it has done is kept in direct.json, so a restart keeps an active
/// interval turn.
class DirectPolicy
{
public:
    using Now = std::function<std::int64_t()>;

    DirectPolicy(std::chrono::minutes interval, std::string path, Now now = {});

    /// Why @p target may not be answered directly now; empty: it may.
    std::string refusal(const std::optional<Target>& target);
    /// Counts a direct post that went out.
    void record(const std::optional<Target>& target);
    /// How an answer to @p target goes, for the session: "direct",
    /// "direct from 14:30 UTC (interval 30 min); a draft before", or "a stranger's message: a draft only".
    std::string describe(const std::optional<Target>& target);
    /// Away from home an active interval is shorter.
    void setInterval(std::chrono::minutes interval)
    {
        m_interval = interval;
    }
    /// Whether a post answering @p target takes an active interval.
    bool takesInterval(const std::optional<Target>& target) const
    {
        return m_interval.count() > 0 && needsInterval(target);
    }
    /// When the interval lets the next post of its own go.
    std::int64_t nextTurn() const
    {
        return m_interval.count() > 0 ? m_lastInterval + std::chrono::seconds(m_interval).count() : 0;
    }
    /// Unused reply cap (-1: unlimited).
    int left(const std::optional<Target>& target);

private:
    bool needsInterval(const std::optional<Target>& target) const;
    void load();
    void save() const;

    std::chrono::minutes m_interval;
    std::string m_path;
    Now m_now;
    std::int64_t m_lastInterval = 0;
};

} // namespace Nocti
