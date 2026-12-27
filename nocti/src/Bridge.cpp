// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Bridge.h"

#include "Time.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <regex>
#include <set>
#include <utility>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace Nocti {

namespace {

std::optional<Snowflake> parseSnowflakeField(const nlohmann::json& value)
{
    if (!value.is_string())
        return std::nullopt;
    const auto& text = value.get_ref<const std::string&>();
    if (text.size() < 17 || text.size() > 20)
        return std::nullopt;
    return parseSnowflake(text);
}

std::string filenameFromUrl(std::string_view url, const std::string& fallback)
{
    const auto schemeEnd = url.find("://");
    const auto pathStart = schemeEnd == std::string_view::npos ? 0 : url.find('/', schemeEnd + 3);
    if (pathStart == std::string_view::npos)
        return fallback;
    const auto pathEnd = url.find_first_of("?#", pathStart);
    const std::string_view path =
        url.substr(pathStart, pathEnd == std::string_view::npos ? std::string_view::npos : pathEnd - pathStart);
    const auto slash = path.rfind('/');
    const std::string_view tail = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (tail.empty())
        return fallback;
    std::string decoded;
    decoded.reserve(tail.size());
    for (std::size_t i = 0; i < tail.size(); ++i) {
        if (tail[i] == '%' && i + 2 < tail.size()) {
            const auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return 10 + (c - 'a');
                if (c >= 'A' && c <= 'F')
                    return 10 + (c - 'A');
                return -1;
            };
            const int hi = hex(tail[i + 1]);
            const int lo = hex(tail[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded.push_back(char((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        decoded.push_back(tail[i]);
    }
    return decoded.empty() ? fallback : decoded;
}

bool matchesAllowedPrefix(std::string_view url, const std::vector<std::string>& extraPrefixes)
{
    if (Bridge::isFluxerCdnUrl(url))
        return true;
    for (const auto& prefix : extraPrefixes)
        if (!prefix.empty() && url.starts_with(prefix))
            return true;
    return false;
}

} // namespace

Bridge::Bridge(std::string url, std::string secret, Bots::HttpTransport transport, Now now)
    : m_url(std::move(url))
    , m_secret(std::move(secret))
    , m_transport(std::move(transport))
    , m_now(now ? std::move(now) : Now(unixNow))
{
    while (!m_url.empty() && m_url.back() == '/')
        m_url.pop_back();
}

std::int64_t Bridge::currentTime() const
{
    return m_now ? m_now() : unixNow();
}

std::string Bridge::hmacHex(const std::string& secret, std::string_view message)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    unsigned char* out =
        HMAC(EVP_sha256(), secret.data(), int(secret.size()), reinterpret_cast<const unsigned char*>(message.data()),
             message.size(), digest.data(), &length);
    if (!out || length == 0)
        return {};
    static constexpr char Hex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(std::size_t(length) * 2);
    for (unsigned int i = 0; i < length; ++i) {
        hex.push_back(Hex[(digest[i] >> 4) & 0x0f]);
        hex.push_back(Hex[digest[i] & 0x0f]);
    }
    return hex;
}

bool Bridge::constantTimeEqual(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    if (a.empty())
        return true;
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

std::string Bridge::normalizeUrl(const std::string& raw)
{
    if (raw.empty())
        return {};
    std::string url = raw;
    if (url.back() == '/')
        url.pop_back();
    const bool https = url.starts_with("https://");
    const bool http = url.starts_with("http://");
    if (!https && !http)
        return {};
    if (http && !Bots::loopbackUrl(url))
        return {};
    const std::string_view rest = std::string_view(url).substr(https ? 8 : 7);
    if (rest.empty())
        return {};
    // No path, query, fragment, userinfo or whitespace.
    for (const char c : rest) {
        if (c == '/' || c == '?' || c == '#' || c == '@' || std::isspace(static_cast<unsigned char>(c)))
            return {};
    }
    // Validate host[:port] (IPv6 bracketed host or hostname/IPv4).
    std::string_view host = rest;
    std::string_view port;
    if (rest.front() == '[') {
        const auto close = rest.find(']');
        if (close == std::string_view::npos || close == 1)
            return {};
        host = rest.substr(1, close - 1);
        for (const char c : host) {
            if (!(std::isxdigit(static_cast<unsigned char>(c)) || c == ':'))
                return {};
        }
        const std::string_view tail = rest.substr(close + 1);
        if (!tail.empty()) {
            if (tail.front() != ':' || tail.size() == 1)
                return {};
            port = tail.substr(1);
        }
    } else {
        const auto colon = rest.find(':');
        if (colon != std::string_view::npos) {
            host = rest.substr(0, colon);
            port = rest.substr(colon + 1);
            if (port.empty())
                return {};
        }
        if (host.empty())
            return {};
        for (const char c : host) {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-'))
                return {};
        }
    }
    if (!port.empty()) {
        if (port.size() > 5)
            return {};
        int value = 0;
        for (const char c : port) {
            if (!std::isdigit(static_cast<unsigned char>(c)))
                return {};
            value = value * 10 + (c - '0');
        }
        if (value < 1 || value > 65535)
            return {};
    }
    return url;
}

bool Bridge::isFluxerCdnUrl(std::string_view url)
{
    return url.starts_with("https://media.fluxerusercontent.com/")
        || url.starts_with("https://cdn.fluxerusercontent.com/") || url.starts_with("https://fluxerusercontent.com/");
}

nlohmann::json Bridge::messageAttachments(const nlohmann::json& message, const std::vector<std::string>& extraPrefixes)
{
    nlohmann::json found = nlohmann::json::array();
    if (!message.is_object())
        return found;
    std::set<std::string> seen;
    if (message.contains("attachments") && message["attachments"].is_array()) {
        for (const auto& item : message["attachments"]) {
            if (!item.is_object())
                continue;
            found.push_back(item);
            if (item.contains("url") && item["url"].is_string())
                seen.insert(item["url"].get<std::string>());
        }
    }
    if (!message.contains("_bridged") || !message["_bridged"].is_object())
        return found;

    int extra = 0;
    const auto addUrl = [&](const std::string& url, const nlohmann::json* mediaObj) {
        if (!matchesAllowedPrefix(url, extraPrefixes) || !seen.insert(url).second)
            return;
        ++extra;
        const std::string fallback = std::format("fluxer-{}", extra);
        nlohmann::json item = {{"id", fallback},
                               {"filename", filenameFromUrl(url, fallback)},
                               {"url", url},
                               {"content_type", ""},
                               {"size", 0LL}};
        if (mediaObj && mediaObj->is_object()) {
            if (mediaObj->contains("width") && (*mediaObj)["width"].is_number_integer())
                item["width"] = (*mediaObj)["width"];
            if (mediaObj->contains("height") && (*mediaObj)["height"].is_number_integer())
                item["height"] = (*mediaObj)["height"];
        }
        found.push_back(std::move(item));
    };

    if (message.contains("embeds") && message["embeds"].is_array()) {
        for (const auto& embed : message["embeds"]) {
            if (!embed.is_object())
                continue;
            for (const char* key : {"image", "video", "thumbnail"}) {
                if (!embed.contains(key) || !embed[key].is_object())
                    continue;
                const auto& media = embed[key];
                if (media.contains("url") && media["url"].is_string())
                    addUrl(media["url"].get<std::string>(), &media);
            }
        }
    }
    if (message.contains("content") && message["content"].is_string()) {
        static const std::regex urlRe(R"re(https?://[^\s<>()"'\[\]]+)re");
        const auto& content = message["content"].get_ref<const std::string&>();
        for (std::sregex_iterator it(content.begin(), content.end(), urlRe), end; it != end; ++it) {
            std::string url = (*it)[0].str();
            while (!url.empty()
                   && (url.back() == '.' || url.back() == ',' || url.back() == ';' || url.back() == ':'
                       || url.back() == '!' || url.back() == '?' || url.back() == ')'))
                url.pop_back();
            addUrl(url, nullptr);
        }
    }
    return found;
}

BridgeResult Bridge::lookup(Snowflake messageId, Snowflake webhookId)
{
    if (!enabled()) {
        BridgeResult out;
        out.failed = true;
        out.why = "bridge is not configured";
        return out;
    }

    const std::lock_guard lock(m_mutex);
    if (const auto cached = m_cache.find(messageId); cached != m_cache.end())
        return cached->second;

    const std::int64_t now = currentTime();
    if (m_downUntil > 0 && now < m_downUntil) {
        BridgeResult out;
        out.webhook = true;
        out.failed = true;
        out.why =
            std::format("{} ({} s ago; asked again from {} s on)", m_downWhy,
                        std::max<std::int64_t>(0, now - m_downSince), std::max<std::int64_t>(0, m_downUntil - now));
        return out;
    }

    const auto fail = [&](std::string why) {
        m_downSince = now;
        m_downUntil = now + BackoffSeconds;
        m_downWhy = why;
        BridgeResult out;
        out.webhook = true;
        out.failed = true;
        out.why = std::move(why);
        return out;
    };

    const std::string path = std::format("/bridged/discord/{}?webhook={}", messageId, webhookId);
    const std::string timeStr = std::to_string(now);
    const std::string sign = hmacHex(m_secret, std::format("request\n{}\n{}", timeStr, path));

    Bots::HttpRequest request;
    request.method = "GET";
    request.url = m_url + path;
    request.headers = {"X-Wimsy-Time: " + timeStr, "X-Wimsy-Sign: " + sign};

    const Bots::HttpResponse response = m_transport(request);
    if (response.status == 0)
        return fail(std::format("{} could not be reached: {}", m_url,
                                response.error.empty() ? "network error" : response.error));
    if (response.status != 200) {
        std::string detail = response.body.substr(0, MaxBody);
        try {
            const auto parsed = nlohmann::json::parse(detail);
            if (parsed.is_object() && parsed.contains("error") && parsed["error"].is_string())
                detail = parsed["error"].get<std::string>();
        } catch (const std::exception&) {
        }
        return fail(std::format("{} answered {}: {}", m_url, response.status, detail));
    }
    if (response.body.size() > MaxBody)
        return fail(std::format("{} answered more than {} bytes", m_url, MaxBody));

    const std::string gotSign = response.header("x-wimsy-sign");
    const std::string wantSign = hmacHex(m_secret, std::format("response\n{}\n{}\n{}", timeStr, path, response.body));
    if (gotSign.size() != wantSign.size() || !constantTimeEqual(gotSign, wantSign))
        return fail(std::format("{}'s answer is not signed with the secret: it is not the bridge's", m_url));

    nlohmann::json body;
    try {
        body = nlohmann::json::parse(response.body);
    } catch (const std::exception&) {
        return fail(std::format("{} answered invalid JSON", m_url));
    }
    if (!body.is_object() || !body.contains("webhook") || !body["webhook"].is_boolean() || !body.contains("bridged")
        || !body["bridged"].is_boolean())
        return fail(std::format("{} answered unexpected JSON", m_url));

    BridgeResult result;
    result.webhook = body["webhook"].get<bool>();
    result.bridged = body["bridged"].get<bool>();
    if (result.bridged) {
        const auto author = body.contains("author") ? parseSnowflakeField(body["author"]) : std::nullopt;
        if (!author)
            return fail(std::format("{} answered invalid bridged author", m_url));
        result.author = *author;
        if (body.contains("name") && !body["name"].is_null()) {
            if (!body["name"].is_string())
                return fail(std::format("{} answered invalid bridged name", m_url));
            result.name = body["name"].get<std::string>();
        }
        if (body.contains("linked") && !body["linked"].is_null()) {
            const auto linked = parseSnowflakeField(body["linked"]);
            if (!linked)
                return fail(std::format("{} answered invalid linked id", m_url));
            result.linked = *linked;
        }
    } else if (body.contains("why") && body["why"].is_string()) {
        result.why = body["why"].get<std::string>();
    }

    m_downUntil = 0;
    m_downWhy.clear();
    m_cache[messageId] = result;
    m_order.push_back(messageId);
    while (m_order.size() > MaxCache) {
        m_cache.erase(m_order.front());
        m_order.pop_front();
    }
    return result;
}

nlohmann::json Bridge::resolve(const nlohmann::json& message, const NameLookup& resolveName)
{
    if (!enabled() || !message.is_object() || !message.contains("webhook_id"))
        return message;
    const Snowflake messageId = idOf(message, "id");
    const Snowflake webhookId = idOf(message, "webhook_id");
    if (!messageId || !webhookId)
        return message;

    const BridgeResult got = lookup(messageId, webhookId);
    if (!got.webhook && !got.failed)
        return message; // another webhook, not the bridge's

    nlohmann::json out = message;
    if (got.failed) {
        out["_bridged"] = {{"via", "Fluxer, unverified: the lookup failed: " + got.why}, {"unverified", true}};
        return out;
    }
    if (!got.bridged) {
        out["_bridged"] = {{"via", "Fluxer, unverified: " + (got.why.empty() ? std::string("no record") : got.why)},
                           {"unverified", true}};
        return out;
    }

    const std::string fluxer = std::format("{} ({})", got.name.empty() ? "a Fluxer account" : got.name, got.author);
    if (!got.linked) {
        out["_bridged"] = {{"via", std::format("Fluxer, unverified: {} linked no Discord account", fluxer)},
                           {"fluxer", fluxer},
                           {"unverified", true}};
        return out;
    }

    std::string name;
    if (resolveName)
        name = resolveName(got.linked);
    if (name.empty())
        name = std::to_string(got.linked);

    out.erase("webhook_id");
    out["author"] = {{"id", std::to_string(got.linked)}, {"username", name}, {"global_name", name}, {"bot", false}};
    out["_bridged"] = {{"via", std::format("Fluxer (linked: {})", name)}, {"fluxer", fluxer}, {"unverified", false}};
    return out;
}

} // namespace Nocti
