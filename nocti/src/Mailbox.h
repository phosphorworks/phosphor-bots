// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace Nocti {

/// A refusal or I/O failure of the local IPC mailbox.
struct MailboxError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

constexpr std::size_t MaxMailboxMessages = 256;
constexpr std::size_t MaxMailBodyBytes = 4096;
constexpr std::size_t MaxMailKindBytes = 32;
constexpr std::size_t DefaultMailLimit = 50;
constexpr std::int64_t PeerStaleSeconds = 300;

/// One record in a bot's JSONL mailbox.
struct MailMessage
{
    std::uint64_t seq = 0;
    std::int64_t at = 0;
    std::string from = {};
    std::string to = {};
    std::string kind = "note";
    std::int64_t task = 0;
    std::string body = {};
};

/// Filter options for reading a bot's mailbox.
struct ReadMailOptions
{
    std::uint64_t afterSeq = 0;
    bool unreadOnly = false;
    std::size_t limit = DefaultMailLimit;
};

/// Messages read from a bot's mailbox together with its ack and latest sequence numbers.
struct ReadMailResult
{
    std::vector<MailMessage> messages;
    std::uint64_t ackSeq = 0;
    std::uint64_t lastSeq = 0;
};

/// A running bot session recorded under `<dir>/peers/<bot>.json`.
struct PeerInfo
{
    std::string bot = {};
    std::int64_t pid = 0;
    std::uint64_t pidStart = 0;
    std::string cwd = {};
    std::int64_t task = 0;
    std::int64_t updatedAt = 0;
};

/// Checks whether @p pid (started at @p pidStart ticks when non-zero) is still running.
using PeerProbe = std::function<bool(std::int64_t pid, std::uint64_t pidStart)>;

/// Default IPC directory: NOCTI_IPC_DIR, else $XDG_STATE_HOME/phosphor-bots/ipc, else
/// $HOME/.local/state/phosphor-bots/ipc. Throws MailboxError when none is set.
std::string defaultIpcDir();

/// Appends one validated message to `<dir>/<to>.jsonl` under an exclusive flock, compacting at
/// MaxMailboxMessages and calling fsync before unlocking.
MailMessage sendMail(const std::string& dir, const std::string& from, const std::string& to, const std::string& body,
                     const std::string& kind = "note", std::int64_t task = 0, std::int64_t now = 0);

/// Reads messages for @p bot under a shared flock, skipping any truncated or corrupt lines safely.
ReadMailResult readMail(const std::string& dir, const std::string& bot, const ReadMailOptions& options = {});

/// Advances `<dir>/<bot>.ack` monotonically to at least @p seq under an exclusive flock. Returns the stored seq.
std::uint64_t ackMail(const std::string& dir, const std::string& bot, std::uint64_t seq);

/// Parses field 22 (starttime) after the last ')' of a Linux `/proc/<pid>/stat` line.
std::optional<std::uint64_t> parseProcStatStartTime(std::string_view statLine);

/// Reads the process start time of @p pid from `/proc/<pid>/stat` on Linux; std::nullopt elsewhere or on error.
std::optional<std::uint64_t> processStartTime(std::int64_t pid);

/// Writes `<dir>/peers/<bot>.json` atomically (mode 0600) under `<dir>/peers.lock`.
PeerInfo registerPeer(const std::string& dir, const PeerInfo& peer);

/// Removes `<dir>/peers/<bot>.json` under `<dir>/peers.lock`. When @p expectedPid > 0, removes the file only if
/// its recorded pid matches @p expectedPid. Returns true if removed.
bool unregisterPeer(const std::string& dir, const std::string& bot, std::int64_t expectedPid = 0);

/// Lists live peer records from `<dir>/peers/*.json`, verifying liveness with @p probe (defaulting to `/proc`
/// start-time verification on Linux or `kill(pid, 0)` on other POSIX systems). Unlinks confirmed-dead peer files
/// when @p pruneDead is true without touching unrelated files.
std::vector<PeerInfo> livePeers(const std::string& dir, std::int64_t now = 0, PeerProbe probe = {},
                                bool pruneDead = true);

nlohmann::json toJson(const MailMessage& message);
nlohmann::json toJson(const PeerInfo& peer);

} // namespace Nocti
