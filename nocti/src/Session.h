// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Common.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace Nocti {

/// How the parent session starts one bot: whether it loads Claude Code's
/// channel, whether it activates the bot for pull/task mode (Antigravity or
/// Claude Code without --channels), and which harness started it ("claude",
/// "agy", or empty when unknown).
struct SessionActivation
{
    bool channel = true;
    bool pull = false;
    std::string harness;
};

/// An incoming Discord message that still owes an answer from the session.
/// Holds only IDs and timestamps, never message text or private content.
struct AwaitedMessage
{
    Snowflake channel = 0;
    Snowflake message = 0;
    std::int64_t receivedAt = 0;
    std::uint64_t seq = 0;
};

/// Bounded tracker of incoming Discord messages that still owe an answer.
class Awaited
{
public:
    static constexpr std::size_t MaxEntries = 64;

    /// Records @p message in @p channel as owing an answer. Updates an existing
    /// entry in place and evicts the oldest entry when full.
    void add(Snowflake channel, Snowflake message, std::int64_t receivedAt, std::uint64_t seq = 0);
    /// Clears @p message if tracked. Returns true when an entry was removed.
    bool clear(Snowflake message);
    void clearAll();
    bool contains(Snowflake message) const;
    std::size_t count() const
    {
        return m_items.size();
    }
    bool empty() const
    {
        return m_items.empty();
    }
    const std::vector<AwaitedMessage>& items() const
    {
        return m_items;
    }

private:
    std::vector<AwaitedMessage> m_items;
};

/// Persistent session state written to <stateDir>/session.json so lifecycle
/// hooks can observe whether the bot is active, whether discord_next is armed,
/// and which Discord messages still owe an answer.
struct SessionState
{
    int format = 1;
    std::string bot;
    std::string harness;
    bool active = false;
    std::uint64_t lastSeq = 0;
    bool nextArmed = false;
    std::int64_t updatedAt = 0;
    std::string lastHookEvent;
    std::int64_t lastHookAt = 0;
    std::string sessionId;
    std::vector<AwaitedMessage> awaited;
};

/// The path of the session state file inside @p stateDir.
std::string sessionPath(const std::string& stateDir);

/// The path of the sibling lock file that serializes read-modify-write updates
/// to session.json across processes.
std::string sessionLockPath(const std::string& stateDir);

/// RAII exclusive advisory lock (`flock(LOCK_EX)`) on `<stateDir>/session.lock`.
class SessionLock
{
public:
    explicit SessionLock(const std::string& stateDir);
    ~SessionLock();
    SessionLock(const SessionLock&) = delete;
    SessionLock& operator=(const SessionLock&) = delete;

private:
    int m_fd = -1;
};

/// Serializes and parses SessionState JSON (includes `owed` count and `awaited` list).
nlohmann::json toJson(const SessionState& state);
SessionState sessionStateFromJson(const nlohmann::json& json);

/// Reads <stateDir>/session.json. Returns std::nullopt when missing or invalid JSON.
std::optional<SessionState> loadSessionState(const std::string& path);
/// Reads <stateDir>/session.json. Returns default state when missing or invalid.
SessionState readSessionState(const std::string& path);
/// Writes @p state atomically (mode 600) to @p path.
bool writeSessionState(const std::string& path, const SessionState& state);

/// Inputs for ground-truth bot liveness classification (never probes live processes directly).
struct BotLivenessInput
{
    bool lockHeld = false; ///< ground-truth flock held on <stateDir>/<bot>.lock
    bool hasSessionFile = false; ///< true when <stateDir>/session.json exists and parsed
    SessionState session = {}; ///< contents of <stateDir>/session.json
    bool hasWorkingTask = false; ///< bot holds an active claimed or working task
    bool needsOwner = false; ///< bot waits on the owner (question, ask rule or verifier streak)
    bool coolingDown = false; ///< bot is in a rate-limit cooldown
    bool isRouter = false; ///< bot runs the router daemon
    std::int64_t now = 0;
};

/// Ground-truth bot liveness classification matching Agent Fleet's contract.
struct BotLiveness
{
    std::string state; ///< works, waits, quiet or gone
    bool ended = false; ///< true when state is gone
};

/// Active activity window (seconds) for an unarmed active session before it settles to quiet.
constexpr std::int64_t ActiveLivenessWindowSeconds = 120;

/// Classifies a bot into ground-truth liveness ("works", "waits", "quiet", "gone") and ended flag.
BotLiveness classifyBotLiveness(const BotLivenessInput& input);

/// Evaluates an Antigravity lifecycle hook event against @p state and the hook
/// payload @p hookJson, updates @p state's lifecycle fields, and returns the
/// decision JSON object ({} or {"decision":"continue","reason":...}).
nlohmann::json handleSessionHook(SessionState& state, const nlohmann::json& hookJson, const std::string& eventOverride,
                                 std::int64_t now, bool runningFallback = false);

/// Whether the Claude Code session whose command line is @p args loads the bot
/// @p bot as a channel: `server:BOT` after `--channels` or
/// `--dangerously-load-development-channels`. Claude Code tells an MCP server
/// nothing of it, so its command line is all there is. True when @p args is
/// not Claude Code's, or empty: then nothing is known, and the bot behaves as
/// before.
bool loadsChannel(const std::vector<std::string>& args, const std::string& bot);

/// Decides whether the parent session activates @p bot from its command line
/// (@p args), the process NOCTI_ACTIVE variable (@p activeEnv) and the
/// --active flag (@p forceActive).
SessionActivation detectSession(const std::vector<std::string>& args, const std::string& bot,
                                const std::string& activeEnv = {}, bool forceActive = false);

/// The command line of this process's parent (Linux, /proc); empty when it
/// cannot be read.
std::vector<std::string> parentArgs();

/// Whether @p roleEnv (NOCTI_ROLE) or @p taskEnv (NOCTI_TASK_ID) marks an auto-spawned worker session.
bool isWorkerSession(std::string_view roleEnv, std::string_view taskEnv);

/// Returns the refusal reason for task tools, or empty when allowed. When @p active and @p workerSession are
/// both true, task tools access the shared task list while Discord stays single-owner. Otherwise @p botRefusal
/// applies unchanged.
std::string taskToolRefusal(bool active, bool workerSession, std::string_view botRefusal);

} // namespace Nocti
