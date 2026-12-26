// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Discord.h"

#include "Log.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <thread>

namespace Bots {

namespace {

constexpr std::string_view Api = "https://discord.com/api/v10";
constexpr int MaxTries = 4;

/// A file name fit for a Content-Disposition header: no quote, no line break, no slash.
std::string headerName(const std::string& name)
{
    std::string out;
    for (const char c : name)
        out += (c == '"' || c == '\\' || c == '/' || c == '\r' || c == '\n') ? '_' : c;
    return out.empty() ? std::string("file") : out;
}

/// A boundary that no file carries.
std::string boundaryFor(const std::vector<Upload>& files)
{
    for (unsigned n = 0;; ++n) {
        const std::string boundary = std::format("phosphor-bots-{:08x}", 0x7c3f9a1eU + n);
        if (std::none_of(files.begin(), files.end(), [&](const Upload& file) {
                return file.bytes.find(boundary) != std::string::npos;
            }))
            return boundary;
    }
}

/// Discord's multipart message: payload_json, then files[0], files[1]…
std::string multipart(Json payload, const std::vector<Upload>& files, const std::string& boundary)
{
    if (!payload.is_object())
        payload = Json::object();
    Json attachments = Json::array();
    for (std::size_t i = 0; i < files.size(); ++i)
        attachments.push_back({{"id", i}, {"filename", headerName(files[i].name)}});
    payload["attachments"] = attachments;
    std::string out = std::format(
        "--{}\r\nContent-Disposition: form-data; name=\"payload_json\"\r\n"
        "Content-Type: application/json\r\n\r\n{}\r\n",
        boundary, payload.dump(-1, ' ', false, Json::error_handler_t::replace));
    for (std::size_t i = 0; i < files.size(); ++i) {
        out += std::format(
            "--{}\r\nContent-Disposition: form-data; name=\"files[{}]\"; filename=\"{}\"\r\n"
            "Content-Type: application/octet-stream\r\n\r\n",
            boundary, i, headerName(files[i].name));
        out += files[i].bytes;
        out += "\r\n";
    }
    out += std::format("--{}--\r\n", boundary);
    return out;
}

std::chrono::milliseconds secondsText(const std::string& text)
{
    // strtod: libc++ before LLVM 20 (FreeBSD 15's) has no float from_chars.
    // The program never sets a locale, so the decimal point is '.'.
    char* end = nullptr;
    const double seconds = std::strtod(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(seconds) || seconds < 0)
        return std::chrono::milliseconds(0);
    // A limit Discord gives is never long; a nonsense one must not stop us for good.
    return std::chrono::milliseconds(long(std::min(seconds, 600.0) * 1000.0 + 0.5));
}

bool allDigits(std::string_view text)
{
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
        return c >= '0' && c <= '9';
    });
}

std::string stringField(const Json& object, const char* key)
{
    if (!object.is_object() || !object.contains(key) || !object[key].is_string())
        return {};
    return object[key].get<std::string>();
}

int intField(const Json& object, const char* key, int fallback)
{
    if (!object.is_object() || !object.contains(key) || !object[key].is_number_integer())
        return fallback;
    return object[key].get<int>();
}

bool boolField(const Json& object, const char* key, bool fallback)
{
    if (!object.is_object() || !object.contains(key) || !object[key].is_boolean())
        return fallback;
    return object[key].get<bool>();
}

Json localizationsField(const Json& object, const char* key)
{
    if (!object.is_object() || !object.contains(key) || !object[key].is_object())
        return Json::object();
    return object[key];
}

Json normalizeChoice(const Json& choice)
{
    if (!choice.is_object())
        return Json::object();
    return {
        {"name", stringField(choice, "name")},
        {"value", choice.contains("value") ? choice["value"] : Json()},
        {"name_localizations", localizationsField(choice, "name_localizations")},
    };
}

Json normalizeOption(const Json& option)
{
    if (!option.is_object())
        return Json::object();
    Json choices = Json::array();
    if (option.contains("choices") && option["choices"].is_array()) {
        for (const auto& choice : option["choices"])
            choices.push_back(normalizeChoice(choice));
    }
    Json options = Json::array();
    if (option.contains("options") && option["options"].is_array()) {
        for (const auto& sub : option["options"])
            options.push_back(normalizeOption(sub));
    }
    Json channelTypes = Json::array();
    if (option.contains("channel_types") && option["channel_types"].is_array())
        channelTypes = option["channel_types"];
    return {
        {"type", intField(option, "type", 0)},
        {"name", stringField(option, "name")},
        {"description", stringField(option, "description")},
        {"required", boolField(option, "required", false)},
        {"autocomplete", boolField(option, "autocomplete", false)},
        {"choices", std::move(choices)},
        {"options", std::move(options)},
        {"channel_types", std::move(channelTypes)},
        {"min_value", option.contains("min_value") ? option["min_value"] : Json()},
        {"max_value", option.contains("max_value") ? option["max_value"] : Json()},
        {"min_length", option.contains("min_length") ? option["min_length"] : Json()},
        {"max_length", option.contains("max_length") ? option["max_length"] : Json()},
        {"name_localizations", localizationsField(option, "name_localizations")},
        {"description_localizations", localizationsField(option, "description_localizations")},
    };
}

Json normalizeCommand(const Json& command)
{
    if (!command.is_object())
        return Json::object();
    Json options = Json::array();
    if (command.contains("options") && command["options"].is_array()) {
        for (const auto& option : command["options"])
            options.push_back(normalizeOption(option));
    }
    Json defaultPermissions = nullptr;
    if (command.contains("default_member_permissions") && command["default_member_permissions"].is_string())
        defaultPermissions = command["default_member_permissions"];
    return {
        {"type", intField(command, "type", 1)},
        {"name", stringField(command, "name")},
        {"description", stringField(command, "description")},
        {"default_member_permissions", std::move(defaultPermissions)},
        {"nsfw", boolField(command, "nsfw", false)},
        {"options", std::move(options)},
        {"name_localizations", localizationsField(command, "name_localizations")},
        {"description_localizations", localizationsField(command, "description_localizations")},
    };
}

std::vector<Json> normalizeCommandList(const Json& list)
{
    std::vector<Json> normalized;
    normalized.reserve(list.size());
    for (const auto& command : list)
        normalized.push_back(normalizeCommand(command));
    std::sort(normalized.begin(), normalized.end(), [](const Json& a, const Json& b) {
        const std::string nameA = stringField(a, "name");
        const std::string nameB = stringField(b, "name");
        if (nameA != nameB)
            return nameA < nameB;
        return intField(a, "type", 1) < intField(b, "type", 1);
    });
    return normalized;
}

} // namespace

std::optional<Snowflake> parseSnowflake(std::string_view text)
{
    Snowflake value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc{} || end != text.data() + text.size() || value == 0)
        return std::nullopt;
    return value;
}

Snowflake idOf(const Json& object, const char* key)
{
    if (!object.is_object() || !object.contains(key))
        return 0;
    const Json& value = object[key];
    if (value.is_string())
        return parseSnowflake(value.get<std::string>()).value_or(0);
    if (value.is_number_unsigned())
        return value.get<Snowflake>();
    return value.is_number_integer() && value.get<std::int64_t>() > 0 ? Snowflake(value.get<std::int64_t>()) : 0;
}

std::string avatarUrl(const Json& user)
{
    const Snowflake id = idOf(user, "id");
    if (!id || !user.contains("avatar") || !user["avatar"].is_string())
        return {};
    return std::format("https://cdn.discordapp.com/avatars/{}/{}.png?size=64", id, user["avatar"].get<std::string>());
}

std::string discordUserAgent(std::string_view bot, std::string_view version)
{
    return std::format("DiscordBot ({}, {}) {}", HomePage, version, bot);
}

std::string githubUserAgent(std::string_view bot, std::string_view version)
{
    return std::format("{}/{} (+{})", bot, version, HomePage);
}

Discord::Discord(std::string token, std::string userAgent, HttpTransport transport, Sleep sleep)
    : m_token(std::move(token))
    , m_userAgent(std::move(userAgent))
    , m_transport(std::move(transport))
    , m_sleep(sleep ? std::move(sleep) : Sleep([](std::chrono::milliseconds d) {
        std::this_thread::sleep_for(d);
    }))
{
}

std::string Discord::routeKey(const std::string& method, const std::string& path)
{
    // Discord's major parameters (channel, guild, webhook) keep their id: each
    // is a bucket of its own. Other ids are one route.
    std::string key = method + " ";
    std::string_view rest = path;
    std::string_view previous;
    std::string_view beforePrevious;
    while (!rest.empty()) {
        if (rest.front() == '/')
            rest.remove_prefix(1);
        const auto slash = rest.find('/');
        const std::string_view part = rest.substr(0, slash);
        rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash);
        const auto query = part.find('?');
        const std::string_view segment = part.substr(0, query);
        key += '/';
        // The token of an interaction or of a webhook is a secret: the key goes into log lines.
        if (allDigits(previous) && (beforePrevious == "interactions" || beforePrevious == "webhooks"))
            key += "{token}";
        else if (allDigits(segment) && previous != "channels" && previous != "guilds" && previous != "webhooks")
            key += "{id}";
        else
            key += segment;
        beforePrevious = previous;
        previous = segment;
    }
    // A message's deletion has its own limit.
    if (method == "DELETE" && allDigits(previous))
        key += "#delete";
    return key;
}

DiscordResult Discord::call(const std::string& method, const std::string& path, const Json& body)
{
    return call(method, path, body, {});
}

DiscordResult Discord::call(const std::string& method, const std::string& path, const Json& body,
                            const std::vector<Upload>& files)
{
    const std::string route = routeKey(method, path);
    HttpRequest request;
    request.method = method;
    request.url = std::string(Api) + path;
    request.headers = {
        "Authorization: Bot " + m_token,
        "User-Agent: " + m_userAgent,
    };
    if (!files.empty()) {
        const std::string boundary = boundaryFor(files);
        request.headers.emplace_back(std::format("Content-Type: multipart/form-data; boundary={}", boundary));
        request.body = multipart(body, files, boundary);
    } else if (!body.is_null()) {
        request.headers.emplace_back("Content-Type: application/json");
        request.body = body.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    DiscordResult result;
    for (int attempt = 0; attempt < MaxTries; ++attempt) {
        std::chrono::milliseconds wait{0};
        {
            const std::lock_guard lock(m_restMutex);
            const auto now = Clock::now();
            auto ready = m_globalReady;
            if (const auto it = m_routeReady.find(route); it != m_routeReady.end() && it->second > ready)
                ready = it->second;
            if (ready > now)
                wait = std::chrono::duration_cast<std::chrono::milliseconds>(ready - now);
        }
        if (wait > std::chrono::milliseconds(0))
            m_sleep(wait);

        const HttpResponse response = m_transport(request);
        result.status = response.status;
        result.error = response.error;
        result.body = response.body.empty() ? Json() : Json::parse(response.body, nullptr, false);
        if (result.body.is_discarded())
            result.body = Json();

        if (response.header("x-ratelimit-remaining") == "0") {
            const auto now = Clock::now();
            const auto resetAt = now + secondsText(response.header("x-ratelimit-reset-after"));
            const std::lock_guard lock(m_restMutex);
            auto& entry = m_routeReady[route];
            if (resetAt > entry)
                entry = resetAt;
            if (m_routeReady.size() > 512) {
                std::erase_if(m_routeReady, [&](const auto& item) {
                    return item.second <= now;
                });
            }
        }

        if (response.status == 429) {
            std::chrono::milliseconds retryWait = secondsText(response.header("retry-after"));
            if (result.body.is_object() && result.body.contains("retry_after")
                && result.body["retry_after"].is_number())
                retryWait = secondsText(std::to_string(result.body["retry_after"].get<double>()));
            const bool global = response.header("x-ratelimit-global") == "true"
                || (result.body.is_object() && result.body.value("global", false));
            const auto now = Clock::now();
            const auto readyAt = now + retryWait;
            {
                const std::lock_guard lock(m_restMutex);
                auto& entry = global ? m_globalReady : m_routeReady[route];
                if (readyAt > entry)
                    entry = readyAt;
                if (!global && m_routeReady.size() > 512) {
                    std::erase_if(m_routeReady, [&](const auto& item) {
                        return item.second <= now;
                    });
                }
            }
            Log::info("discord", "{} {}: rate limited, waiting {} ms{}", method, route, retryWait.count(),
                      global ? " (global)" : "");
            continue;
        }
        if (response.status >= 500 || response.status == 0) {
            // Discord's own trouble, or the network's: a short wait, then again.
            Log::info("discord", "{} {}: {} {}", method, route, response.status,
                      response.status == 0 ? response.error : std::string("server error"));
            if (attempt + 1 < MaxTries)
                m_sleep(std::chrono::milliseconds(1000 << attempt));
            continue;
        }
        return result;
    }
    return result;
}

DiscordResult Discord::send(Snowflake channel, Json message, std::optional<Snowflake> replyTo)
{
    message["allowed_mentions"] = {{"parse", Json::array()}, {"replied_user", false}};
    if (replyTo)
        message["message_reference"] = {{"message_id", std::to_string(*replyTo)}, {"fail_if_not_exists", false}};
    return call("POST", std::format("/channels/{}/messages", channel), message);
}

DiscordResult Discord::edit(Snowflake channel, Snowflake message, const Json& content)
{
    Json body = content;
    body["allowed_mentions"] = {{"parse", Json::array()}, {"replied_user", false}};
    return call("PATCH", std::format("/channels/{}/messages/{}", channel, message), body);
}

DiscordResult Discord::remove(Snowflake channel, Snowflake message)
{
    return call("DELETE", std::format("/channels/{}/messages/{}", channel, message));
}

DiscordResult Discord::message(Snowflake channel, Snowflake id)
{
    return call("GET", std::format("/channels/{}/messages/{}", channel, id));
}

DiscordResult Discord::messages(Snowflake channel, Snowflake before)
{
    if (before)
        return call("GET", std::format("/channels/{}/messages?limit=100&before={}", channel, before));
    return call("GET", std::format("/channels/{}/messages?limit=100", channel));
}

DiscordResult Discord::gatewayBot()
{
    return call("GET", "/gateway/bot");
}

bool Discord::sameCommands(const Json& registered, const Json& desired)
{
    if (!registered.is_array() || !desired.is_array())
        return false;
    return normalizeCommandList(registered) == normalizeCommandList(desired);
}

DiscordResult Discord::syncGuildCommands(Snowflake application, Snowflake guild, const Json& commands)
{
    const std::string path = std::format("/applications/{}/guilds/{}/commands", application, guild);
    const DiscordResult existing = call("GET", path);
    if (existing.ok() && existing.body.is_array() && sameCommands(existing.body, commands)) {
        Log::info("discord", "guild {} commands already match, skipping PUT", guild);
        return existing;
    }
    if (!existing.ok())
        Log::info("discord", "GET {} failed ({}), falling back to PUT", path, existing.status);
    return call("PUT", path, commands);
}

} // namespace Bots
