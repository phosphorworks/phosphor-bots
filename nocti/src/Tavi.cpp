// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Tavi.h"

#include "JsonFile.h"
#include "Log.h"
#include "Settings.h"
#include "SlotWatch.h"
#include "Time.h"
#include "Usage.h"
#include "Version.h"

#include <algorithm>
#include <charconv>
#include <csignal>
#include <filesystem>
#include <format>
#include <set>
#include <stdexcept>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace Nocti {

using Json = nlohmann::json;
using Bots::DiscordResult;
using Bots::GatewayEvent;
using Bots::idOf;
using Bots::Snowflake;

namespace {

constexpr int StateFormat = 1;
constexpr auto TickEvery = std::chrono::seconds(30);
constexpr std::int64_t SlotWatchEvery = 60; ///< seconds between two passes of the slot watcher
constexpr std::size_t MaxRequest = 600; ///< the bytes of a request in a hand-off line
constexpr std::size_t MaxMissed = 20; ///< the links of one notice
constexpr std::size_t MaxView = 1900; ///< below Discord's 2,000 characters of a message
constexpr int ChangeSeconds = 120; ///< tools/change start fetches and makes a worktree
constexpr std::int64_t WorktreeRetry = 600; ///< the seconds before a worktree that was not made is tried again
constexpr std::int64_t PostRetry = 120; ///< the seconds before a hand-off line that did not post is tried again
constexpr std::int64_t ClaimWait = 600; ///< the seconds that a bot has to claim a task after its hand-off
constexpr int MissedTries = 3; ///< the reads of the missed messages of one start, while a channel gives no answer
constexpr int MissedPages = 10; ///< the pages of 100 messages that one channel is read for at a start
constexpr std::size_t MaxSeen = 200; ///< the channels and threads whose last message is kept

const char* const Check = "✅";
const char* const Cross = "❌";

bool isThread(int type)
{
    return type == 10 || type == 11 || type == 12;
}

std::string textOf(const Json& object, const char* key)
{
    return object.is_object() && object.contains(key) && object[key].is_string() ? object[key].get<std::string>()
                                                                                 : std::string();
}

/// @p text without each mention of the user @p user.
std::string withoutMention(std::string text, Snowflake user)
{
    for (const auto& form : {std::format("<@{}>", user), std::format("<@!{}>", user)})
        for (auto at = text.find(form); at != std::string::npos; at = text.find(form))
            text.erase(at, form.size());
    return Bots::trim(text);
}

/// @p text cut to @p length bytes at a character, with its lines kept.
std::string cutBytes(const std::string& text, std::size_t length)
{
    if (text.size() <= length)
        return text;
    std::size_t at = length - 3;
    while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80)
        --at;
    return text.substr(0, at) + "\u2026";
}

std::string windowText(const Json& window)
{
    if (!window.is_object())
        return "unknown";
    return std::format("{:.0f}% ({} old)", window.value("used", 0.0), spanText(window.value("age", std::int64_t(0))));
}

} // namespace

Tavi::Tavi(Config config, Sources sources)
    : m_config(std::move(config))
    , m_sources(std::move(sources))
    , m_discord(m_config.token, Bots::discordUserAgent("nocti", Version), m_sources.discord)
    , m_commandDiscord(m_config.token, Bots::discordUserAgent("nocti", Version),
                       m_sources.commandDiscord ? m_sources.commandDiscord : m_sources.discord,
                       // Discord wants the answer of a command within 3 seconds, and the gateway thread has its
                       // heartbeats: no wait for a rate limit and no second try.
                       [](std::chrono::milliseconds) {
                           throw std::runtime_error("no time to wait");
                       })
    , m_bridge(m_config.bridgeUrl, m_config.bridgeSecret, m_sources.discord, m_sources.now)
{
    m_since = now();
    if (!m_config.stateDir.empty()) {
        std::error_code error;
        std::filesystem::create_directories(m_config.stateDir, error);
        std::filesystem::permissions(m_config.stateDir, std::filesystem::perms::owner_all, error);
        load();
    }
}

void Tavi::writeState()
{
    if (m_config.stateDir.empty())
        return;
    std::vector<double> times(m_modelTimes.begin(), m_modelTimes.end());
    std::sort(times.begin(), times.end());
    Bots::saveJsonState(m_config.stateDir + "/router.json",
                        {{"format", StateFormat},
                         {"bot", m_config.bot},
                         {"model", m_config.routeModel},
                         {"score", m_config.routeScore},
                         {"since", m_since},
                         {"updated", now()},
                         {"messages", m_messages},
                         {"model_answers", m_modelAnswers},
                         {"model_seconds", times.empty() ? Json(nullptr) : Json(times[times.size() / 2])},
                         {"handed", m_handed}});
}

Tavi::~Tavi()
{
    stop();
    if (m_lockFd >= 0)
        ::close(m_lockFd);
}

std::string Tavi::refusal(const Config& config)
{
    if (config.routeBots.empty())
        return "NOCTI_ROUTE_BOTS: needed for --daemon, the bots that get the tasks";
    if (!config.firstAgentChannel)
        return "NOCTI_AGENT_CHANNELS: needed for --daemon, the channel of the hand-offs";
    for (const auto& worker : config.routeBots)
        if (worker.bot == config.bot)
            return "NOCTI_ROUTE_BOTS: the router itself is in the list, and it takes no task";
    return {};
}

bool Tavi::lock()
{
    if (m_lockFd >= 0)
        return true;
    if (m_config.stateDir.empty())
        return false;
    const int fd =
        ::open((m_config.stateDir + "/" + m_config.bot + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return false;
    }
    m_lockFd = fd;
    return true;
}

void Tavi::start()
{
    {
        const std::lock_guard guard(m_queueMutex);
        if (m_gateway || m_stop)
            return;
        m_running = true;
    }
    m_gateway = std::make_unique<Bots::Gateway>(
        m_config.token, m_config.bot, Bots::discordUserAgent("nocti", Version),
        [this](GatewayEvent event) {
            try {
                handle(event);
            } catch (const std::exception& problem) {
                Log::info(m_config.bot, "{} failed: {}", event.type, problem.what());
            }
        },
        [this](const std::string& reason) {
            // No gateway, no router: the process ends with an error, and its unit sees that.
            Log::info(m_config.bot, "the gateway stopped: {}", reason);
            m_failed = true;
            ::kill(::getpid(), SIGTERM);
        });
    // The reactions in servers too (GUILD_MESSAGE_REACTIONS), for a suggestion. The router reads no DM.
    m_gateway->setIntents(Bots::GatewaySession::Intents | (1 << 10));
    m_gateway->start();
    m_worker = std::thread([this] {
        auto nextTick = std::chrono::steady_clock::now() + TickEvery;
        for (;;) {
            {
                std::unique_lock lock(m_queueMutex);
                m_queueChanged.wait_until(lock, nextTick, [this] {
                    return m_stop || !m_queue.empty();
                });
                if (m_stop)
                    return;
            }
            drain();
            if (std::chrono::steady_clock::now() < nextTick)
                continue;
            nextTick = std::chrono::steady_clock::now() + TickEvery;
            try {
                tick();
            } catch (const std::exception& problem) {
                Log::info(m_config.bot, "a tick failed: {}", problem.what());
            }
        }
    });
}

void Tavi::stop()
{
    // The gateway first: no new event comes. Then the worker, which ends after the step that it is in.
    if (m_gateway)
        m_gateway->stop();
    m_gateway.reset();
    {
        const std::lock_guard lock(m_queueMutex);
        m_stop = true;
    }
    m_queueChanged.notify_all();
    if (m_worker.joinable())
        m_worker.join();
}

void Tavi::drain()
{
    for (;;) {
        GatewayEvent event;
        {
            const std::lock_guard lock(m_queueMutex);
            if (m_queue.empty() || m_stop)
                return;
            event = std::move(m_queue.front());
            m_queue.pop_front();
        }
        try {
            process(event);
        } catch (const std::exception& problem) {
            Log::info(m_config.bot, "{} failed: {}", event.type, problem.what());
        }
    }
}

std::int64_t Tavi::now() const
{
    return m_sources.now ? m_sources.now() : Bots::unixNow();
}

std::string Tavi::root()
{
    std::string root = m_sources.root.empty() ? m_config.workRoot : m_sources.root;
    if (root.empty())
        root = m_sources.tasks->setting("work-root");
    // The repositories are the folders of the root that are git checkouts. A new clone counts at once.
    m_repos = Bots::RepoNames();
    std::error_code error;
    if (!root.empty())
        for (const auto& entry : std::filesystem::directory_iterator(root, error))
            if (entry.is_directory(error) && std::filesystem::exists(entry.path() / ".git", error))
                m_repos.add(entry.path().filename().string());
    return root;
}

void Tavi::load()
{
    const auto state = Bots::loadJsonState(m_config.stateDir + "/route.json", StateFormat);
    if (!state)
        return;
    // A file that is damaged in one place loses that entry, and the router starts.
    if (state->contains("seen") && (*state)["seen"].is_object())
        for (const auto& [channel, entry] : (*state)["seen"].items())
            if (const auto id = Bots::parseSnowflake(channel); id && entry.is_object())
                m_seen[*id] = {idOf(entry, "message"), idOf(entry, "guild")};
    if (state->contains("unrouted") && (*state)["unrouted"].is_array())
        for (const auto& entry : (*state)["unrouted"])
            if (entry.is_object() && idOf(entry, "channel") && idOf(entry, "message"))
                m_unrouted.push_back({idOf(entry, "channel"), idOf(entry, "message"), idOf(entry, "guild")});
    if (state->contains("suggestions") && (*state)["suggestions"].is_object())
        for (const auto& [message, entry] : (*state)["suggestions"].items())
            if (const auto id = Bots::parseSnowflake(message); id && entry.is_object()) {
                const bool number = entry.contains("probability") && entry["probability"].is_number();
                m_suggestions[*id] = {idOf(entry, "channel"),   idOf(entry, "message"),
                                      idOf(entry, "guild"),     textOf(entry, "size"),
                                      textOf(entry, "request"), number ? entry["probability"].get<double>() : 0.0};
            }
}

void Tavi::save()
{
    if (m_config.stateDir.empty())
        return;
    Json seen = Json::object();
    for (const auto& [channel, entry] : m_seen)
        seen[std::to_string(channel)] = {{"message", std::to_string(entry.first)},
                                         {"guild", std::to_string(entry.second)}};
    Json unrouted = Json::array();
    for (const auto& entry : m_unrouted)
        unrouted.push_back({{"channel", std::to_string(entry.channel)},
                            {"message", std::to_string(entry.message)},
                            {"guild", std::to_string(entry.guild)}});
    Json suggestions = Json::object();
    for (const auto& [message, entry] : m_suggestions)
        suggestions[std::to_string(message)] = {{"channel", std::to_string(entry.channel)},
                                                {"message", std::to_string(entry.message)},
                                                {"guild", std::to_string(entry.guild)},
                                                {"size", entry.size},
                                                {"request", entry.request},
                                                {"probability", entry.probability}};
    Bots::saveJsonState(
        m_config.stateDir + "/route.json",
        {{"format", StateFormat}, {"seen", seen}, {"unrouted", unrouted}, {"suggestions", suggestions}});
}

void Tavi::keepChannels(const Json& list, Snowflake guild)
{
    if (!list.is_array())
        return;
    for (const auto& channel : list)
        if (const Snowflake id = idOf(channel, "id"))
            m_channels[id] = {guild ? guild : idOf(channel, "guild_id"), idOf(channel, "parent_id"),
                              channel.value("type", 0)};
}

void Tavi::keepRoles(const Json& roles)
{
    if (!roles.is_array())
        return;
    for (const auto& role : roles) {
        // Discord marks a bot's managed role with tags.bot_id.
        if (!role.is_object() || !role.contains("tags"))
            continue;
        const Snowflake owner = idOf(role["tags"], "bot_id");
        for (const auto& worker : m_config.routeBots)
            if (owner && worker.user == owner)
                m_botRoles[idOf(role, "id")] = worker.bot;
    }
}

std::optional<Tavi::ChannelInfo> Tavi::channelInfo(Snowflake id)
{
    if (const auto it = m_channels.find(id); it != m_channels.end())
        return it->second;
    const DiscordResult result = m_discord.call("GET", std::format("/channels/{}", id));
    if (!result.ok())
        return std::nullopt;
    const ChannelInfo info{idOf(result.body, "guild_id"), idOf(result.body, "parent_id"), result.body.value("type", 0)};
    m_channels[id] = info;
    return info;
}

bool Tavi::watched(Snowflake channel, const ChannelInfo& info) const
{
    const Snowflake top = isThread(info.type) && info.parent ? info.parent : channel;
    if (m_config.agentChannels.contains(top) || m_config.agentChannels.contains(channel))
        return false;
    return m_config.channels.empty() || m_config.channels.contains(top) || m_config.channels.contains(channel);
}

std::string Tavi::replyBot(const Json& data) const
{
    if (!data.contains("referenced_message") || !data["referenced_message"].is_object())
        return {};
    const Json& parent = data["referenced_message"];
    const Snowflake author = idOf(parent.contains("author") ? parent["author"] : Json(), "id");
    for (const auto& worker : m_config.routeBots)
        if (author && worker.user == author)
            return worker.bot;
    return {};
}

std::string Tavi::mentionBot(const Json& data) const
{
    if (data.contains("mentions") && data["mentions"].is_array())
        for (const auto& worker : m_config.routeBots)
            for (const auto& user : data["mentions"])
                if (idOf(user, "id") == worker.user)
                    return worker.bot;
    if (data.contains("mention_roles") && data["mention_roles"].is_array())
        for (const auto& role : data["mention_roles"]) {
            const auto id = role.is_string() ? Bots::parseSnowflake(role.get<std::string>()) : std::nullopt;
            // A role that the worker bots answer to (NOCTI_ROUTE_ROLES) reaches them: the first stands for them.
            if (id && m_config.routeRoles.contains(*id) && !m_config.routeBots.empty())
                return m_config.routeBots.front().bot;
            if (const auto it = id ? m_botRoles.find(*id) : m_botRoles.end(); it != m_botRoles.end())
                return it->second;
        }
    return {};
}

void Tavi::handle(const GatewayEvent& event)
{
    // On the gateway thread: the ids of the bot, and the answer of the slash command, which Discord wants
    // within 3 seconds. They need no state of the worker.
    if (event.type == "READY") {
        m_me = idOf(event.data.contains("user") ? event.data["user"] : Json(), "id");
        const Snowflake application =
            idOf(event.data.contains("application") ? event.data["application"] : Json(), "id");
        m_application = application ? application : m_me.load();
        // Here, and not when the worker reads the event: a message of the time in between comes by the gateway.
        m_upSince = m_sources.now
            ? m_sources.now() * 1000
            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                  .count();
    } else if (event.type == "INTERACTION_CREATE") {
        interaction(event.data);
        return;
    }
    // Only what the worker reads waits in the queue.
    static const std::set<std::string> read = {
        "READY",          "GUILD_CREATE",        "CHANNEL_CREATE", "CHANNEL_UPDATE",    "CHANNEL_DELETE",
        "THREAD_CREATE",  "THREAD_UPDATE",       "THREAD_DELETE",  "GUILD_ROLE_CREATE", "GUILD_ROLE_UPDATE",
        "MESSAGE_CREATE", "MESSAGE_REACTION_ADD"};
    if (!read.contains(event.type))
        return;
    // The messages and the reactions of other people are nothing to the router: they do not fill the queue.
    // Bridged webhook messages wait for the worker thread to ask the bridge who wrote them.
    if (event.type == "MESSAGE_CREATE"
        && idOf(event.data.contains("author") ? event.data["author"] : Json(), "id") != m_config.owner
        && !(m_bridge.enabled() && event.data.is_object() && event.data.contains("webhook_id")))
        return;
    if (event.type == "MESSAGE_REACTION_ADD" && idOf(event.data, "user_id") != m_config.owner)
        return;
    bool now = false;
    {
        const std::lock_guard lock(m_queueMutex);
        m_queue.push_back(event);
        now = !m_running;
    }
    if (now)
        drain();
    else
        m_queueChanged.notify_all();
}

void Tavi::process(const GatewayEvent& event)
{
    const std::lock_guard lock(m_mutex);
    if (event.type == "READY") {
        Log::info(m_config.bot, "up as {}; {} bots get tasks", m_me.load(), m_config.routeBots.size());
        // The list knows the router as a bot with the agent "router", and where its state file is.
        m_sources.tasks->registerBot(
            {m_config.bot, m_config.account, "router", {}, m_config.routeModel, m_config.stateDir, 0, {}, 0, {}});
        writeState();
        // The roles of the worker bots come with the servers: the list of the missed messages waits for them.
        m_missedPending = true;
        m_missedTries = 0;
        m_missedWait = 1;
        m_guildsExpected =
            event.data.contains("guilds") && event.data["guilds"].is_array() ? int(event.data["guilds"].size()) : 0;
        if (m_guildsExpected == 0)
            reportMissed();
    } else if (event.type == "GUILD_CREATE") {
        const Snowflake guild = idOf(event.data, "id");
        keepChannels(event.data.contains("channels") ? event.data["channels"] : Json(), guild);
        keepChannels(event.data.contains("threads") ? event.data["threads"] : Json(), guild);
        keepRoles(event.data.contains("roles") ? event.data["roles"] : Json());
        registerCommand(guild);
        if (m_missedPending && --m_guildsExpected <= 0)
            reportMissed();
    } else if (event.type == "CHANNEL_CREATE" || event.type == "CHANNEL_UPDATE" || event.type == "THREAD_CREATE"
               || event.type == "THREAD_UPDATE") {
        keepChannels(Json::array({event.data}), 0);
    } else if (event.type == "CHANNEL_DELETE" || event.type == "THREAD_DELETE") {
        m_channels.erase(idOf(event.data, "id"));
        if (m_seen.erase(idOf(event.data, "id")))
            save();
    } else if (event.type == "GUILD_ROLE_CREATE" || event.type == "GUILD_ROLE_UPDATE") {
        if (event.data.contains("role"))
            keepRoles(Json::array({event.data["role"]}));
    } else if (event.type == "MESSAGE_CREATE") {
        message(event.data);
    } else if (event.type == "MESSAGE_REACTION_ADD") {
        reaction(event.data);
    }
}

std::string Tavi::link(Snowflake guild, Snowflake channel, Snowflake message)
{
    return std::format("https://discord.com/channels/{}/{}/{}", guild, channel, message);
}

std::string Tavi::line(const std::string& name, std::map<std::string, std::string> values) const
{
    values.emplace("name", m_config.name);
    values.emplace("owner", std::format("<@{}>", m_config.owner));
    const auto found = m_config.persona.route.find(name);
    const std::string text = found == m_config.persona.route.end() ? std::string() : found->second;
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        const auto close = text[at] == '{' ? text.find('}', at) : std::string::npos;
        const auto value = close == std::string::npos ? values.end() : values.find(text.substr(at + 1, close - at - 1));
        if (value == values.end()) {
            out += text[at++];
            continue;
        }
        out += value->second;
        at = close + 1;
    }
    return out;
}

DiscordResult Tavi::post(Snowflake channel, const std::string& text, const std::vector<Snowflake>& pings,
                         Snowflake replyTo)
{
    return post(channel, text, pings, replyTo, {});
}

DiscordResult Tavi::post(Snowflake channel, const std::string& text, const std::vector<Snowflake>& pings,
                         Snowflake replyTo, const std::string& nonce)
{
    Json users = Json::array();
    for (const Snowflake user : pings)
        users.push_back(std::to_string(user));
    Json body = {{"content", cutBytes(text, MaxView)},
                 {"allowed_mentions", {{"parse", Json::array()}, {"users", users}, {"replied_user", false}}},
                 {"flags", 4}}; // no link previews
    // Discord::call sends a post again when no answer came. The nonce keeps those sends one message. It does
    // not join a later hand-off of the same task, which is a new line.
    if (!nonce.empty()) {
        body["nonce"] = nonce;
        body["enforce_nonce"] = true;
    }
    if (replyTo)
        body["message_reference"] = {{"message_id", std::to_string(replyTo)}, {"fail_if_not_exists", false}};
    // Not Discord::send, which lets no mention ping: a hand-off pings its bot.
    const DiscordResult result = m_discord.call("POST", std::format("/channels/{}/messages", channel), body);
    if (!result.ok())
        Log::info(m_config.bot, "a post to {} failed ({})", channel, result.status);
    return result;
}

void Tavi::wrote()
{
    if (m_sources.fleet)
        m_sources.fleet->refresh();
}

void Tavi::message(const Json& data)
{
    if (!data.is_object() || !data.contains("guild_id"))
        return;
    Json effective = data;
    if (data.contains("webhook_id")) {
        if (!m_bridge.enabled())
            return;
        effective = m_bridge.resolve(data);
        if (effective.contains("webhook_id"))
            return;
    }
    // A plain message or a reply. Discord also writes messages in the owner's name, such as "started a thread".
    if (const int type = effective.value("type", 0); type != 0 && type != 19)
        return;
    const Snowflake author = idOf(effective.contains("author") ? effective["author"] : Json(), "id");
    const Snowflake channel = idOf(effective, "channel_id");
    const Snowflake id = idOf(effective, "id");
    const Snowflake guild = idOf(effective, "guild_id");
    if (!channel || !id || author != m_config.owner)
        return;
    const auto info = channelInfo(channel);
    if (!info || !watched(channel, *info))
        return;
    // The read of the missed messages finds this message too: it is routed here, so it is not in that list.
    if (m_missedPending)
        m_live[id] = channel;
    m_opened = false;
    try {
        route(effective, channel, id, guild, *info);
    } catch (const std::exception& problem) {
        Log::info(m_config.bot, "a message was not routed: {}", problem.what());
        // The task list gave no answer, or refused the task. The message is kept, and the next list of the
        // messages that the router did not route holds it. With a task that has its size, the ticks go on.
        if (!m_opened) {
            m_unrouted.push_back({channel, id, guild});
            while (m_unrouted.size() > MaxMissed)
                m_unrouted.pop_front();
        }
    }
    // The mark of the last message that the router saw in the channel. While the list of the missed messages
    // waits for a channel, the read of that list moves the mark.
    auto& mark = m_seen[channel];
    if (!m_missedPending || !mark.first)
        mark = {std::max(mark.first, id), guild};
    // The channels with the oldest last message go first.
    while (m_seen.size() > MaxSeen)
        m_seen.erase(std::min_element(m_seen.begin(), m_seen.end(), [](const auto& a, const auto& b) {
            return a.second.first < b.second.first;
        }));
    save();
}

void Tavi::route(const Json& data, Snowflake channel, Snowflake id, Snowflake guild, const ChannelInfo& info)
{
    RouteInput input;
    input.text = withoutMention(textOf(data, "content"), m_me.load());
    input.replyBot = replyBot(data);
    input.mentionBot = mentionBot(data);
    input.thread = isThread(info.type);
    // The model was tuned with messages of bots as the replied message. The text of a person does not go
    // into the prompt, so no one but the owner and the bots has a word in the route.
    if (data.contains("referenced_message") && data["referenced_message"].is_object()) {
        const Json& parent = data["referenced_message"];
        const Json author = parent.contains("author") ? parent["author"] : Json();
        if (author.is_object() && author.contains("bot") && author["bot"].is_boolean() && author["bot"].get<bool>())
            input.parent = textOf(parent, "content");
    }
    root(); // reads the names of the repositories
    // The time of each answer of the model, for the state file.
    bool asked = false;
    const RouteModel timed = [&](const std::string& parent, const std::string& text) {
        asked = true;
        const auto start = std::chrono::steady_clock::now();
        auto answer = m_sources.model ? m_sources.model(parent, text) : std::nullopt;
        if (answer) {
            ++m_modelAnswers;
            m_modelTimes.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
            if (m_modelTimes.size() > 50)
                m_modelTimes.pop_front();
        }
        return answer;
    };
    const RouteDecision decision = decideRoute(input, m_repos, timed);
    ++m_messages;
    writeState();
    // The model answers again: the next time that it does not, the agent channel hears of it again.
    // The notice closes also after a restart, when this process did not see the model go down.
    if (asked && decision.kind != RouteDecision::Kind::Unknown && m_modelNotice) {
        m_sources.tasks->closeNotice("model-down");
        m_modelDown = false;
        m_modelNotice = false;
        wrote();
    }
    const std::string origin = std::format("{}/{}", channel, id);
    switch (decision.kind) {
    case RouteDecision::Kind::Bot:
    case RouteDecision::Kind::None:
        return;
    case RouteDecision::Kind::Task:
        assignNew(openTask(decision.request, decision.size, decision.step, decision.probability, origin));
        return;
    case RouteDecision::Kind::Suggest: {
        const DiscordResult sent = post(channel, line("suggest", {{"size", decision.size}}), {m_config.owner}, id);
        if (const Snowflake suggestion = sent.ok() ? idOf(sent.body, "id") : 0) {
            m_suggestions[suggestion] = {
                channel, id, guild, decision.size, decision.request, decision.probability.value_or(0)};
            // The oldest suggestions go: the owner did not answer them.
            while (m_suggestions.size() > 50)
                m_suggestions.erase(m_suggestions.begin());
            save();
        }
        return;
    }
    case RouteDecision::Kind::Unknown: {
        // No guess. Inside a thread the model would only suggest, so a message there opens nothing. Elsewhere
        // the message stays in the list as a task of no size, so that no request is lost.
        std::string name;
        if (!input.thread) {
            const Task task = openTask(decision.request, "", decision.step, std::nullopt, origin);
            // A message that came a second time gave the task that there is: it keeps what it has.
            if (task.state == "open" && task.bot.empty() && task.size.empty() && task.reason.empty()) {
                m_sources.tasks->setReason(task.id, "the model gave no answer");
                name = task.name();
            }
        }
        m_sources.tasks->notice("route", "the model of the route gives no answer", 0, {}, "model-down");
        m_modelNotice = true;
        // One line for the time that the model is down, not one for each message.
        if (!m_modelDown && !name.empty()) {
            m_modelDown = true;
            post(m_config.firstAgentChannel, line("no-model", {{"task", name}}), {});
        }
        wrote();
        return;
    }
    }
}

Task Tavi::openTask(const std::string& request, const std::string& size, const std::string& step,
                    std::optional<double> probability, const std::string& origin)
{
    NewTask task;
    task.request = request;
    task.size = size;
    task.routeStep = step;
    task.routeProbability = probability;
    task.source = m_config.bot;
    task.origin = origin;
    task.once = true;
    const Task made = m_sources.tasks->add(task);
    // A task with a size: the ticks go on with it. A task of no size waits for the owner, who must hear of it.
    m_opened = !size.empty();
    wrote();
    return made;
}

void Tavi::assignNew(const Task& task)
{
    // A message that came a second time (after a crash) gave the task that there is. When that task has its
    // bot or its reason already, this hand-off would be a second line: the ticks go on with it.
    if (task.state == "open" && task.bot.empty() && task.reason.empty())
        assign(task);
}

void Tavi::assign(const Task& task)
{
    TaskList& list = *m_sources.tasks;
    const std::int64_t at = now();
    const auto stays = [&](const std::string& reason, const std::string& kind) {
        // One line for each new reason, not one each tick.
        if (task.reason == reason)
            return;
        list.setReason(task.id, reason);
        // The notice of the reason before goes: one notice says why the task waits now.
        list.closeNotice("wait-" + task.name());
        list.notice(kind, std::format("{} stays open: {}", task.name(), reason), task.id, {}, "wait-" + task.name());
        post(m_config.firstAgentChannel,
             line("waiting", {{"task", task.name()}, {"size", task.size}, {"reason", reason}}), {});
        wrote();
    };

    // The directory first, because a worktree takes time. A task that has a directory keeps it. Else it is the
    // worktree of a new change set for work in one repository, or the workspace checkout.
    const std::string base = root();
    std::string directory = task.directory;
    if (directory.empty()) {
        if (base.empty()) {
            stays("the folder of the repositories is not known (NOCTI_WORK_ROOT)", "route");
            return;
        }
        directory = base + "/workspace";
        const auto repos = namedRepos(task.request, m_repos);
        if (repos.size() == 1 && repos[0] != "workspace") {
            const std::string set = "task-" + std::to_string(task.id);
            directory = std::format("{}/.worktrees/{}/{}", base, set, repos[0]);
            std::error_code error;
            if (!std::filesystem::is_directory(directory, error)) {
                // A command that failed runs again after 10 minutes, not at each tick.
                if (const auto retry = m_worktreeRetry.find(task.id);
                    retry != m_worktreeRetry.end() && at < retry->second)
                    return;
                if (m_sources.run)
                    m_sources.run({base + "/workspace/tools/change", "start", set, repos[0]});
                if (!std::filesystem::is_directory(directory, error)) {
                    m_worktreeRetry[task.id] = at + WorktreeRetry;
                    stays(std::format("workspace/tools/change start {} {} made no worktree", set, repos[0]), "route");
                    return;
                }
            }
        }
    }
    m_worktreeRetry.erase(task.id);
    // A hand-off line that did not post is tried again after 2 minutes, not at each tick.
    if (const auto retry = m_postRetry.find(task.id); retry != m_postRetry.end() && at < retry->second)
        return;

    const auto active = list.list("active");
    std::vector<BotState> states;
    for (const auto& worker : m_config.routeBots) {
        BotState state;
        state.bot = worker.bot;
        state.agent = worker.agent;
        if (const auto row = list.bot(worker.bot)) {
            state.session = !row->stateDir.empty() && m_sources.locked
                && m_sources.locked(row->stateDir + "/" + worker.bot + ".lock");
            state.cooling = row->cooldownUntil > at;
            if (!row->stateDir.empty())
                state.usage = readUsage(usagePath(row->stateDir));
        }
        state.hasTask = std::any_of(active.begin(), active.end(), [&](const Task& other) {
            return other.id != task.id && other.bot == worker.bot;
        });
        states.push_back(std::move(state));
    }
    const Pick pick = pickBot(states, task.size == "big" ? "agy" : "claude", list.usageStop(), at);
    if (pick.bot.empty()) {
        stays(pick.reason, pick.usageStop ? "usage" : "route");
        return;
    }

    Task handed;
    try {
        // The list refuses when the bot got another task, or the owner changed this one, since the pick.
        handed = list.handOff(task.id, pick.bot, directory, task.size);
    } catch (const TaskError& problem) {
        Log::info(m_config.bot, "{} is not handed off: {}", task.name(), problem.what());
        return;
    }
    Snowflake user = 0;
    for (const auto& worker : m_config.routeBots)
        if (worker.bot == pick.bot)
            user = worker.user;
    const auto slash = task.origin.find('/');
    const Snowflake channel = Bots::parseSnowflake(task.origin.substr(0, slash)).value_or(0);
    const Snowflake message =
        slash == std::string::npos ? 0 : Bots::parseSnowflake(task.origin.substr(slash + 1)).value_or(0);
    const auto info = channel ? channelInfo(channel) : std::nullopt;
    const std::string mention = std::format("<@{}>", user);
    std::string text =
        line("handoff",
             {{"bot", mention},
              {"task", handed.name()},
              {"size", handed.size},
              {"request", cutLine(handed.request, MaxRequest)},
              {"directory", directory},
              {"link", message && info ? link(info->guild, channel, message) : std::string("the task list")}});
    // The mention is what wakes the bot. A persona line with no {bot}, or one that the cut to the length of a
    // message takes it from, gets it in front.
    if (cutBytes(text, MaxView).find(mention) == std::string::npos)
        text = mention + " " + text;
    if (!post(m_config.firstAgentChannel, text, {user}, 0, std::format("{}-{}", handed.id, handed.updated)).ok()) {
        // The bot heard nothing: the task has no bot again, and a later tick hands it off.
        const std::string reason = "the hand-off line did not post";
        // A bot that claimed the task in between heard of it another way, and keeps it.
        if (list.takeBack(task.id, pick.bot, reason)) {
            list.notice("route", std::format("{} stays open: {}", task.name(), reason), task.id, {},
                        "wait-" + task.name());
            m_postRetry[task.id] = at + PostRetry;
        }
        wrote();
        return;
    }
    m_postRetry.erase(task.id);
    ++m_handed;
    writeState();
    wrote();
}

void Tavi::tick()
{
    const std::lock_guard lock(m_mutex);
    // The servers did not all come: the list of the missed messages waits one tick for them, and no longer.
    if (m_missedPending && m_missedWait-- <= 0)
        reportMissed();
    TaskList& list = *m_sources.tasks;
    // The slot watcher, each minute: a slot that one run holds over 15 minutes is a notice for the owner.
    if (now() - m_slotsWatched >= SlotWatchEvery) {
        m_slotsWatched = now();
        try {
            if (watchSlots(list, m_sources.run, root(), now()))
                wrote();
        } catch (const std::exception& problem) {
            Log::info(m_config.bot, "the slot watcher failed: {}", problem.what());
        }
    }
    // A bot that did not claim its task in 10 minutes did not hear the hand-off (the router or the session
    // ended in between). The task has no bot again, and it is handed off again below. A task that the owner
    // gave to a bot (`tasks give`) is not the router's, and it stays.
    bool tookBack = false;
    for (const auto& task : list.list("active")) {
        // A task with a reason is one whose claim the directory check refused: the bot heard the hand-off.
        if (task.state != "open" || task.bot.empty() || !task.reason.empty() || now() - task.updated < ClaimWait)
            continue;
        const auto events = list.events(task.id, 1);
        if (events.empty() || events.back().kind != "handed")
            continue;
        list.takeBack(task.id, task.bot, std::format("{} did not claim it", task.bot));
        tookBack = true;
    }
    if (tookBack)
        wrote();
    const auto active = list.list("active");
    for (const auto& task : active)
        if (task.state == "open" && task.bot.empty() && !task.size.empty())
            assign(task);
    const auto ended = [&](const auto& entry) {
        return std::none_of(active.begin(), active.end(), [&](const Task& task) {
            return task.id == entry.first;
        });
    };
    std::erase_if(m_worktreeRetry, ended);
    std::erase_if(m_postRetry, ended);
}

void Tavi::reaction(const Json& data)
{
    if (idOf(data, "user_id") != m_config.owner)
        return;
    const auto found = m_suggestions.find(idOf(data, "message_id"));
    if (found == m_suggestions.end())
        return;
    const std::string emoji = textOf(data.contains("emoji") ? data["emoji"] : Json(), "name");
    if (emoji != Check && emoji != Cross)
        return;
    const Suggestion suggestion = found->second;
    // The task first: when the list refuses it, the suggestion stays for another check mark.
    std::optional<Task> task;
    if (emoji == Check)
        task = openTask(suggestion.request, suggestion.size, "model", suggestion.probability,
                        std::format("{}/{}", suggestion.channel, suggestion.message));
    m_suggestions.erase(found);
    save();
    if (task)
        assignNew(*task);
}

void Tavi::reportMissed()
{
    m_missedPending = false;
    m_missedWait = 0;
    std::vector<std::string> links;
    // The messages whose route failed. They leave the file when the list posted.
    std::set<Snowflake> listed;
    for (const auto& entry : m_unrouted) {
        links.push_back(link(entry.guild, entry.channel, entry.message));
        listed.insert(entry.message);
    }
    const bool hadUnrouted = !m_unrouted.empty();
    bool changed = false;
    bool failed = false; // a channel gave no answer
    bool cut = false; // a channel has more messages than the router reads
    // A message that came since the start is in the queue: the router routes it, so it is not in the list.
    const auto sinceStart = [this](Snowflake id) {
        return std::int64_t((id >> 22) + 1420070400000ULL) >= m_upSince.load();
    };
    std::vector<Snowflake> gone;
    for (auto& [channel, entry] : m_seen) {
        // A channel that the settings took away since is not read.
        if (const auto info = channelInfo(channel); info && !watched(channel, *info)) {
            gone.push_back(channel);
            continue;
        }
        Snowflake cursor = entry.first;
        std::vector<std::pair<Snowflake, std::string>> found;
        for (int page = 0; page < MissedPages; ++page) {
            const DiscordResult result =
                m_discord.call("GET", std::format("/channels/{}/messages?after={}&limit=100", channel, cursor));
            if (result.status == 404) {
                gone.push_back(channel); // the channel or the thread is deleted
                break;
            }
            if (!result.ok() || !result.body.is_array()) {
                Log::info(m_config.bot, "the messages of {} since the last start could not be read ({})", channel,
                          result.status);
                failed = true;
                break;
            }
            Snowflake newest = cursor;
            for (const auto& message : result.body) {
                if (!message.is_object())
                    continue;
                const Snowflake id = idOf(message, "id");
                // Every message moves the place on, also one of another author.
                newest = std::max(newest, id);
                Json effective = message;
                if (effective.contains("webhook_id")) {
                    if (!m_bridge.enabled())
                        continue;
                    effective = m_bridge.resolve(effective);
                    if (effective.contains("webhook_id"))
                        continue;
                }
                if (idOf(effective.contains("author") ? effective["author"] : Json(), "id") != m_config.owner)
                    continue;
                const int type = effective.value("type", 0);
                // A reply to a bot and a mention of a bot reached that bot.
                if ((type == 0 || type == 19) && !sinceStart(id) && !m_live.contains(id) && !listed.contains(id)
                    && replyBot(effective).empty() && mentionBot(effective).empty())
                    found.emplace_back(id, link(entry.second, channel, id));
            }
            const bool more = result.body.size() == 100 && newest != cursor;
            cursor = newest;
            if (!more)
                break;
            cut = cut || page + 1 == MissedPages;
        }
        std::sort(found.begin(), found.end());
        for (auto& [id, text] : found)
            links.push_back(std::move(text));
        changed = changed || cursor != entry.first;
        entry.first = cursor;
    }
    for (const Snowflake channel : gone)
        changed = m_seen.erase(channel) > 0 || changed;
    // A channel that gave no answer is read again at the next ticks, from where the last read ended.
    if (failed && ++m_missedTries < MissedTries)
        m_missedPending = true;
    if (m_missedPending) {
        // The next read of this start finds what this list holds: it is not listed a second time.
        for (const auto& entry : m_unrouted)
            m_live[entry.message] = entry.channel;
    } else {
        // The reads of this start ended. The mark of each channel is past the messages that were routed in
        // that time, also for a channel that gave no answer.
        for (const auto& [message, channel] : m_live)
            if (const auto mark = m_seen.find(channel); mark != m_seen.end() && mark->second.first < message) {
                mark->second.first = message;
                changed = true;
            }
        m_live.clear();
    }
    const auto keep = [&](bool posted) {
        // The list posted: the messages whose route failed leave the file. Else they stay for the next list.
        if (posted)
            m_unrouted.clear();
        if (changed || (posted && hadUnrouted))
            save();
    };
    // After the last read, the list says that a channel gave no answer.
    const bool gaveUp = failed && !m_missedPending;
    if (links.empty() && !cut && !gaveUp) {
        keep(true);
        return;
    }
    // Whole links only: 20 at most, and as many as the message has room for.
    const std::string count = std::to_string(links.size());
    const std::size_t fixed = line("missed", {{"count", count}, {"list", ""}}).size();
    std::string list;
    std::size_t shown = 0;
    for (; shown < links.size() && shown < MaxMissed; ++shown) {
        if (fixed + list.size() + links[shown].size() + 120 > MaxView)
            break;
        list += (shown ? "\n" : "") + links[shown];
    }
    if (shown < links.size())
        list += std::format("\nand {} more", links.size() - shown);
    if (cut)
        list += std::string(list.empty() ? "" : "\n") + "A channel has more messages than I read.";
    if (gaveUp)
        list += std::string(list.empty() ? "" : "\n") + "A channel gave no answer, so I did not read it.";
    const bool posted =
        post(m_config.firstAgentChannel, line("missed", {{"count", count}, {"list", list}}), {m_config.owner}).ok();
    keep(posted);
    m_sources.tasks->notice("route",
                            links.empty() ? std::string("the router did not read every channel at its start")
                                          : std::format("messages that the router did not route: {}", links.size()));
    wrote();
}

void Tavi::registerCommand(Snowflake guild)
{
    const Snowflake application = m_application;
    if (!guild || !application || m_registered[guild])
        return;
    const Json command = {{"name", m_config.command},
                          {"description", m_config.name + ": the task list of the bots"},
                          {"options",
                           Json::array({{{"type", 1},
                                         {"name", "tasks"},
                                         {"description",
                                          "Owner: each bot with its account, task, directory, pull requests and "
                                          "cooldown"}}})}};
    const DiscordResult result = m_discord.syncGuildCommands(application, guild, Json::array({command}));
    // A registration that failed is tried again when the server comes again.
    m_registered[guild] = result.ok();
    if (!result.ok())
        Log::info(m_config.bot, "/{} could not be registered in server {} ({})", m_config.command, guild,
                  result.status);
}

void Tavi::interaction(const Json& data)
{
    if (!data.is_object() || data.value("type", 0) != 2 || !data.contains("data")
        || textOf(data["data"], "name") != m_config.command)
        return;
    const Json& user = data.contains("member") && data["member"].contains("user") ? data["member"]["user"]
        : data.contains("user")                                                   ? data["user"]
                                                                                  : Json();
    const Json options = data["data"].value("options", Json::array());
    const std::string sub = options.empty() ? std::string() : textOf(options[0], "name");
    std::string answer;
    if (idOf(user, "id") != m_config.owner) {
        answer = "Only the owner reads the task list.";
    } else if (sub != "tasks") {
        answer = "No such command.";
    } else {
        StatusSources sources;
        // The view needs the list only: no program starts for it.
        sources.run = [](const std::vector<std::string>&) -> std::optional<std::string> {
            return std::nullopt;
        };
        sources.locked = m_sources.locked;
        sources.now = now();
        sources.dayStart = sources.now - sources.now % 86400;
        try {
            answer = tasksView(gatherStatus(*m_sources.tasks, sources), sources.now);
        } catch (const std::exception& problem) {
            // The owner gets an answer also when the list cannot be read.
            Log::info(m_config.bot, "/{} tasks failed: {}", m_config.command, problem.what());
            answer = "The task list gave no answer. Run `nocti status`.";
        }
    }
    try {
        m_commandDiscord.call(
            "POST", std::format("/interactions/{}/{}/callback", textOf(data, "id"), textOf(data, "token")),
            Json{{"type", 4},
                 {"data", {{"content", answer}, {"flags", 64}, {"allowed_mentions", {{"parse", Json::array()}}}}}});
    } catch (const std::exception&) {
        Log::info(m_config.bot, "/{} got no answer in time", m_config.command);
    }
}

std::string Tavi::tasksView(const Json& status, std::int64_t now)
{
    std::string out;
    const auto text = [](const Json& object, const char* key) {
        return textOf(object, key);
    };
    if (!status.contains("bots") || status["bots"].empty())
        out += "No bot is in the task list. A bot is in the list after its first session.\n";
    else
        for (const auto& bot : status["bots"]) {
            // The router itself takes no task.
            if (text(bot, "agent") == "router")
                continue;
            out += std::format("**{}** ({}, {}): {}\n", text(bot, "bot"),
                               text(bot, "account").empty() ? "no account" : text(bot, "account"),
                               text(bot, "agent").empty() ? "no agent" : text(bot, "agent"),
                               bot.value("session", false) ? "session up" : "no session");
            if (bot.contains("usage"))
                out += std::format("  usage: 5 h {}, 7 d {}\n", windowText(bot["usage"]["five_hour"]),
                                   windowText(bot["usage"]["seven_day"]));
            if (bot.value("cooling_down", false))
                out += std::format("  cooldown until {} ({})\n",
                                   dayClockText(bot.value("cooldown_until", std::int64_t(0)), now),
                                   text(bot, "cooldown_reason"));
            if (bot.contains("task") && bot["task"].is_object()) {
                const Json& task = bot["task"];
                out += std::format("  {} {}: {}\n", text(task, "id"), text(task, "state"),
                                   cutLine(text(task, "request"), 100));
                out += std::format("  directory: {}\n",
                                   text(task, "directory").empty() ? "none" : text(task, "directory"));
                std::string prs;
                if (task.contains("prs") && task["prs"].is_array())
                    for (const auto& pr : task["prs"])
                        if (pr.is_string())
                            prs += (prs.empty() ? "" : ", ") + pr.get<std::string>();
                out += std::format("  pull requests: {}\n", prs.empty() ? "none" : prs);
            } else {
                out += "  no task\n";
            }
        }
    if (status.contains("tasks"))
        for (const auto& task : status["tasks"]) {
            if (text(task, "state") != "open")
                continue;
            out += std::format(
                "{} open{}{}: {}", text(task, "id"), text(task, "size").empty() ? "" : " (" + text(task, "size") + ")",
                text(task, "bot").empty() ? "" : ", for " + text(task, "bot"), cutLine(text(task, "request"), 100));
            if (!text(task, "reason").empty())
                out += std::format(" ({})", text(task, "reason"));
            out += "\n";
        }
    if (status.contains("counts") && status["counts"].is_object())
        out +=
            std::format("{} open, {} active, {} done today (at {})", status["counts"].value("open", 0),
                        status["counts"].value("active", 0), status["counts"].value("done_today", 0), clockText(now));
    if (out.size() <= MaxView)
        return out;
    // Whole lines only, then a line that says the rest is in the terminal.
    const std::string more = "\nThe list is longer: run `nocti status`.";
    const auto end = out.rfind('\n', MaxView - more.size());
    out.resize(end == std::string::npos ? 0 : end);
    return out + more;
}

int runDaemon(Config config)
{
    const std::string id = config.bot;
    if (const std::string refusal = Tavi::refusal(config); !refusal.empty()) {
        Log::info(id, "{}", refusal);
        return 2;
    }
    // The signals wait in this thread: every other thread starts with them blocked.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);

    try {
        Tavi::Sources sources;
        sources.tasks = std::make_shared<TaskList>(config.tasksDb.empty() ? defaultTasksPath() : config.tasksDb);
        Bots::initHttp();
        sources.discord = Bots::makeCurlTransport();
        // Discord wants the answer of a command within 3 seconds.
        sources.commandDiscord = Bots::makeCurlTransport(std::chrono::seconds(5));
        sources.model =
            ollamaRouteModel(Bots::makeCurlTransport(std::chrono::seconds(30)), config.routeUrl, config.routeModel);
        sources.run = [](const std::vector<std::string>& argv) {
            return runCommand(argv, ChangeSeconds);
        };
        Fleet fleet(config.fleetRefresh, "");
        sources.fleet = &fleet;
        Tavi tavi(std::move(config), std::move(sources));
        if (!tavi.lock()) {
            Log::info(id, "another process holds the lock of {}: this one ends", id);
            return 2;
        }
        tavi.start();
        Log::info(id, "up; the router runs");
        int signal = 0;
        sigwait(&signals, &signal);
        tavi.stop();
        // Discord refused the token or an intent: a new start does not help, as for a wrong setting.
        return tavi.failed() ? 2 : 0;
    } catch (const std::exception& problem) {
        // For example a task list that is busy: a new start can help.
        Log::info(id, "{}", problem.what());
        return 1;
    }
}

} // namespace Nocti
