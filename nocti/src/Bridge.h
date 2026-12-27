// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Common.h"
#include "Http.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Nocti {

/// Result of asking Fluxcord's links service (scarletnx/wimsy-core, docs/FLUXCORD.md)
/// who wrote a webhook message bridged from Fluxer.
struct BridgeResult
{
    bool webhook = false; ///< true when the webhook belongs to the Fluxer bridge
    bool bridged = false; ///< true when Fluxcord recorded a Fluxer source author
    Snowflake author = 0; ///< Fluxer author id
    std::string name; ///< Fluxer display/account name (may be empty)
    Snowflake linked = 0; ///< linked Discord user id (0 when unlinked)
    std::string why; ///< reason when bridged is false or the lookup failed
    bool failed = false; ///< true when transport, HTTP status, HMAC or JSON failed
};

/// Two-way HMAC-SHA256 client for Fluxcord's links service:
///   GET <url>/bridged/discord/<message_id>?webhook=<webhook_id>
/// Requests carry X-Wimsy-Time and X-Wimsy-Sign; responses are verified with
/// X-Wimsy-Sign before trusting their JSON body. Caches up to 500 answers and
/// backs off for 30 seconds after a failed lookup.
class Bridge
{
public:
    using Now = std::function<std::int64_t()>;
    using NameLookup = std::function<std::string(Snowflake)>;

    static constexpr std::size_t MaxCache = 500;
    static constexpr std::size_t MaxBody = 4096;
    static constexpr std::int64_t BackoffSeconds = 30;
    static constexpr std::size_t MinSecretLength = 32;

    Bridge() = default;
    Bridge(std::string url, std::string secret, Bots::HttpTransport transport, Now now = {});

    bool enabled() const
    {
        return !m_url.empty() && !m_secret.empty() && bool(m_transport);
    }

    /// Queries the bridge links service for @p messageId posted by @p webhookId.
    BridgeResult lookup(Snowflake messageId, Snowflake webhookId);

    /// Resolves a Discord message JSON object when it carries webhook_id.
    /// - If the bridge is disabled, the message has no webhook_id, or the webhook
    ///   is not one of the bridge's, returns @p message unchanged.
    /// - If the Fluxer author linked a Discord account, returns a copy with
    ///   webhook_id removed, author replaced by that Discord account (using
    ///   @p resolveName when supplied), and "_bridged" metadata attached.
    /// - Otherwise (unlinked author, no record, or failed lookup), returns a copy
    ///   keeping webhook_id and original author (never trusted) with "_bridged"
    ///   marking it unverified.
    nlohmann::json resolve(const nlohmann::json& message, const NameLookup& resolveName = {});

    /// Lowercase hex HMAC-SHA256 of @p message under @p secret.
    static std::string hmacHex(const std::string& secret, std::string_view message);

    /// Constant-time comparison of two equal-length strings.
    static bool constantTimeEqual(std::string_view a, std::string_view b);

    /// Validates a NOCTI_BRIDGE_URL value: https://host[:port][/] or loopback http://...[/]
    /// with no path, query, fragment or userinfo. Returns the normalized URL without
    /// a trailing slash, or empty string when invalid.
    static std::string normalizeUrl(const std::string& raw);

    /// Returns whether @p url points to Fluxer's media CDN (https://media.fluxerusercontent.com/,
    /// https://cdn.fluxerusercontent.com/, or https://fluxerusercontent.com/).
    static bool isFluxerCdnUrl(std::string_view url);

    /// Returns a message's Discord attachments plus any Fluxer CDN media URLs in
    /// embeds or content of a bridged Fluxer message.
    static nlohmann::json messageAttachments(const nlohmann::json& message,
                                             const std::vector<std::string>& extraPrefixes = {});

private:
    std::int64_t currentTime() const;

    std::string m_url;
    std::string m_secret;
    Bots::HttpTransport m_transport;
    Now m_now;

    std::mutex m_mutex;
    std::map<Snowflake, BridgeResult> m_cache;
    std::deque<Snowflake> m_order;
    std::int64_t m_downUntil = 0;
    std::int64_t m_downSince = 0;
    std::string m_downWhy;
};

} // namespace Nocti
