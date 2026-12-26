// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Http.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace Bots {

using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Snowflake = std::uint64_t;

/// A snowflake from its decimal text, or nothing when it is not one.
std::optional<Snowflake> parseSnowflake(std::string_view text);

/// The snowflake under @p key of @p object: Discord's decimal text, or a
/// number (an older state file); 0 when there is none.
Snowflake idOf(const Json& object, const char* key);

/// The 64-pixel avatar of a Discord user object; empty when it has none.
std::string avatarUrl(const Json& user);

/// Where the bots' source lives: their user agents name it.
inline constexpr const char* HomePage = "https://github.com/phosphorworks/phosphor-bots";

/// The user agent Discord asks a bot for: "DiscordBot (URL, VERSION) BOT".
std::string discordUserAgent(std::string_view bot, std::string_view version);
/// The user agent of a bot's GitHub calls: "BOT/VERSION (+URL)".
std::string githubUserAgent(std::string_view bot, std::string_view version);

/// A file a message carries: its name on Discord and its bytes.
struct Upload
{
    std::string name;
    std::string bytes;
};

/// The answer of one call of Discord's REST API.
struct DiscordResult
{
    long status = 0;
    Json body;
    std::string error;
    bool ok() const
    {
        return status >= 200 && status < 300;
    }
};

/// Discord's REST API, v10. Safe for concurrent callers when @p transport is
/// thread-safe. It waits as Discord's rate limits say: a route's bucket when
/// its X-RateLimit-Remaining reaches 0, and the Retry-After of a 429 (each
/// route, or every route for a global one), releasing its lock while sleeping
/// or waiting on the network.
class Discord
{
public:
    using Sleep = std::function<void(std::chrono::milliseconds)>;

    /// @p userAgent: "name/version (+home page)", in Discord's DiscordBot form.
    Discord(std::string token, std::string userAgent, HttpTransport transport, Sleep sleep = {});
    Discord(const Discord&) = delete;
    Discord& operator=(const Discord&) = delete;

    DiscordResult call(const std::string& method, const std::string& path, const Json& body = nullptr);
    /// With @p files, the body goes as multipart/form-data: @p body is its
    /// payload_json (given an attachments list) and each file is files[n].
    DiscordResult call(const std::string& method, const std::string& path, const Json& body,
                       const std::vector<Upload>& files);

    /// POST a message; @p replyTo makes it a reply that pings no one.
    DiscordResult send(Snowflake channel, Json message, std::optional<Snowflake> replyTo = std::nullopt);
    DiscordResult edit(Snowflake channel, Snowflake message, const Json& content);
    DiscordResult remove(Snowflake channel, Snowflake message);
    /// GET a single message in @p channel.
    DiscordResult message(Snowflake channel, Snowflake message);
    /// Up to 100 messages before @p before (0: the newest).
    DiscordResult messages(Snowflake channel, Snowflake before = 0);
    /// GET /gateway/bot: where to connect, and how many sessions are left.
    DiscordResult gatewayBot();

    /// Registers guild application commands only when the registered set
    /// differs from @p commands (after normalizing Discord's defaults and
    /// server-assigned fields). Falls back to PUT when GET fails.
    DiscordResult syncGuildCommands(Snowflake application, Snowflake guild, const Json& commands);

    /// Whether @p registered (from GET guild commands) matches @p desired.
    static bool sameCommands(const Json& registered, const Json& desired);

    /// The route a request counts against: the path with each id but the
    /// channel's (and the webhook's, the guild's) replaced, as Discord buckets
    /// them. Public for the tests.
    static std::string routeKey(const std::string& method, const std::string& path);

private:
    std::string m_token;
    std::string m_userAgent;
    HttpTransport m_transport;
    Sleep m_sleep;
    std::mutex m_restMutex;
    std::map<std::string, Clock::time_point> m_routeReady;
    Clock::time_point m_globalReady{};
};

} // namespace Bots
