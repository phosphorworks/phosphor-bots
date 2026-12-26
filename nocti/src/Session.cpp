// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Session.h"

#include "Files.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace Nocti {

using Json = nlohmann::json;

namespace {

constexpr std::int64_t SessionFreshSeconds = 600;
constexpr std::size_t MaxSessionIdBytes = 64;
constexpr std::size_t MaxEventNameBytes = 64;
constexpr std::size_t MaxShownAwaited = 5;

std::string cleanToken(std::string_view value, std::size_t maxBytes)
{
    std::string out;
    out.reserve(std::min(value.size(), maxBytes));
    for (const char ch : value) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20 || byte == 0x7f)
            continue;
        out += ch;
        if (out.size() >= maxBytes)
            break;
    }
    return out;
}

std::string jsonString(const Json& object, const char* key)
{
    if (!object.is_object() || !object.contains(key) || !object[key].is_string())
        return {};
    return object[key].get<std::string>();
}

bool jsonBool(const Json& object, const char* key)
{
    return object.is_object() && object.contains(key) && object[key].is_boolean() && object[key].get<bool>();
}

std::int64_t jsonInt(const Json& object, const char* key)
{
    return object.is_object() && object.contains(key) && object[key].is_number_integer()
        ? object[key].get<std::int64_t>()
        : 0;
}

std::uint64_t jsonUint(const Json& object, const char* key)
{
    if (!object.is_object() || !object.contains(key))
        return 0;
    const Json& value = object[key];
    if (value.is_number_unsigned())
        return value.get<std::uint64_t>();
    if (value.is_number_integer()) {
        const auto signedVal = value.get<std::int64_t>();
        return signedVal > 0 ? static_cast<std::uint64_t>(signedVal) : 0;
    }
    return 0;
}

constexpr std::string_view ChannelFlags[] = {"--channels", "--dangerously-load-development-channels"};

bool namesBot(std::string_view value, const std::string& bot)
{
    const std::string wanted = "server:" + bot;
    std::size_t at = 0;
    while (at <= value.size()) {
        std::size_t end = value.find_first_of(", ", at);
        if (end == std::string_view::npos)
            end = value.size();
        if (value.substr(at, end - at) == wanted)
            return true;
        at = end + 1;
    }
    return false;
}

bool namesActive(std::string_view value, const std::string& bot)
{
    std::size_t at = 0;
    while (at < value.size()) {
        std::size_t end = value.find_first_of(", ", at);
        if (end == std::string_view::npos)
            end = value.size();
        const std::string_view token = value.substr(at, end - at);
        if (!token.empty() && (token == bot || token == "*"))
            return true;
        at = end + 1;
    }
    return false;
}

bool hasAgyAgent(const std::vector<std::string>& args, const std::string& bot)
{
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg.starts_with("--agent=") && arg.substr(8) == bot)
            return true;
        if (arg == "--agent" && i + 1 < args.size() && args[i + 1] == bot)
            return true;
    }
    return false;
}

} // namespace

bool loadsChannel(const std::vector<std::string>& args, const std::string& bot)
{
    if (args.empty() || std::filesystem::path(args.front()).filename() != "claude")
        return true;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        for (const std::string_view flag : ChannelFlags) {
            if (arg.starts_with(flag) && arg.size() > flag.size() && arg[flag.size()] == '=') {
                if (namesBot(arg.substr(flag.size() + 1), bot))
                    return true;
            } else if (arg == flag) {
                // Its values run to the next option.
                for (std::size_t j = i + 1; j < args.size() && !args[j].starts_with("-"); ++j) {
                    if (namesBot(args[j], bot))
                        return true;
                }
            }
        }
    }
    return false;
}

SessionActivation detectSession(const std::vector<std::string>& args, const std::string& bot,
                                const std::string& activeEnv, bool forceActive)
{
    const std::string parent = args.empty() ? std::string() : std::filesystem::path(args.front()).filename().string();
    const bool envActive = namesActive(activeEnv, bot);
    if (parent == "claude") {
        if (loadsChannel(args, bot))
            return {true, false, "claude"};
        if (forceActive || envActive)
            return {false, true, "claude"};
        return {false, false, "claude"};
    }
    if (parent == "agy") {
        if (forceActive || envActive || hasAgyAgent(args, bot))
            return {false, true, "agy"};
        return {false, false, "agy"};
    }
    if (forceActive || envActive)
        return {false, true, {}};
    return {true, false, {}};
}

std::vector<std::string> parentArgs()
{
    std::ifstream file("/proc/" + std::to_string(::getppid()) + "/cmdline", std::ios::binary);
    if (!file)
        return {};
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\0', at);
        if (end == std::string::npos)
            end = text.size();
        out.emplace_back(text, at, end - at);
        at = end + 1;
    }
    return out;
}

bool isWorkerSession(std::string_view roleEnv, std::string_view taskEnv)
{
    return roleEnv == "worker" || !taskEnv.empty();
}

std::string taskToolRefusal(bool active, bool workerSession, std::string_view botRefusal)
{
    if (active && workerSession)
        return {};
    return std::string(botRefusal);
}

void Awaited::add(Snowflake channel, Snowflake message, std::int64_t receivedAt, std::uint64_t seq)
{
    if (!channel || !message)
        return;
    for (auto& item : m_items) {
        if (item.message == message) {
            item.channel = channel;
            item.receivedAt = receivedAt;
            item.seq = seq;
            return;
        }
    }
    if (m_items.size() >= MaxEntries)
        m_items.erase(m_items.begin());
    m_items.push_back({channel, message, receivedAt, seq});
}

bool Awaited::clear(Snowflake message)
{
    if (!message)
        return false;
    const auto removed = std::erase_if(m_items, [message](const AwaitedMessage& item) {
        return item.message == message;
    });
    return removed > 0;
}

void Awaited::clearAll()
{
    m_items.clear();
}

bool Awaited::contains(Snowflake message) const
{
    return std::any_of(m_items.begin(), m_items.end(), [message](const AwaitedMessage& item) {
        return item.message == message;
    });
}

std::string sessionPath(const std::string& stateDir)
{
    return stateDir.empty() ? std::string() : stateDir + "/session.json";
}

std::string sessionLockPath(const std::string& stateDir)
{
    return stateDir.empty() ? std::string() : stateDir + "/session.lock";
}

SessionLock::SessionLock(const std::string& stateDir)
{
    if (stateDir.empty())
        return;
    std::error_code error;
    std::filesystem::create_directories(stateDir, error);
    if (!error)
        std::filesystem::permissions(stateDir, std::filesystem::perms::owner_all, error);
    const std::string lockFile = sessionLockPath(stateDir);
    m_fd = ::open(lockFile.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (m_fd < 0)
        return;
    while (::flock(m_fd, LOCK_EX) != 0) {
        if (errno != EINTR) {
            ::close(m_fd);
            m_fd = -1;
            return;
        }
    }
}

SessionLock::~SessionLock()
{
    if (m_fd >= 0)
        ::close(m_fd);
}

Json toJson(const SessionState& state)
{
    Json awaited = Json::array();
    for (const auto& item : state.awaited) {
        awaited.push_back({{"channel", std::to_string(item.channel)},
                           {"message", std::to_string(item.message)},
                           {"received_at", item.receivedAt},
                           {"seq", item.seq}});
    }
    return {{"format", state.format},           {"bot", state.bot},
            {"harness", state.harness},         {"active", state.active},
            {"last_seq", state.lastSeq},        {"next_armed", state.nextArmed},
            {"updated_at", state.updatedAt},    {"last_hook_event", state.lastHookEvent},
            {"last_hook_at", state.lastHookAt}, {"session_id", state.sessionId},
            {"owed", state.awaited.size()},     {"awaited", std::move(awaited)}};
}

SessionState sessionStateFromJson(const Json& json)
{
    SessionState state;
    if (!json.is_object())
        return state;
    if (json.contains("format") && json["format"].is_number_integer())
        state.format = json["format"].get<int>();
    state.bot = cleanToken(jsonString(json, "bot"), 32);
    state.harness = cleanToken(jsonString(json, "harness"), 32);
    state.active = jsonBool(json, "active");
    state.lastSeq = jsonUint(json, "last_seq");
    state.nextArmed = jsonBool(json, "next_armed");
    state.updatedAt = jsonInt(json, "updated_at");
    state.lastHookEvent = cleanToken(jsonString(json, "last_hook_event"), MaxEventNameBytes);
    state.lastHookAt = jsonInt(json, "last_hook_at");
    state.sessionId = cleanToken(jsonString(json, "session_id"), MaxSessionIdBytes);
    if (json.contains("awaited") && json["awaited"].is_array()) {
        Awaited tracker;
        for (const auto& entry : json["awaited"]) {
            if (!entry.is_object())
                continue;
            const Snowflake ch = idOf(entry, "channel");
            const Snowflake msg = idOf(entry, "message");
            if (!ch || !msg)
                continue;
            tracker.add(ch, msg, jsonInt(entry, "received_at"), jsonUint(entry, "seq"));
        }
        state.awaited = tracker.items();
    }
    return state;
}

std::optional<SessionState> loadSessionState(const std::string& path)
{
    if (path.empty())
        return std::nullopt;
    const auto text = Bots::readFile(path);
    if (!text)
        return std::nullopt;
    const Json parsed = Json::parse(*text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object())
        return std::nullopt;
    return sessionStateFromJson(parsed);
}

SessionState readSessionState(const std::string& path)
{
    return loadSessionState(path).value_or(SessionState{});
}

BotLiveness classifyBotLiveness(const BotLivenessInput& input)
{
    if (!input.lockHeld)
        return {"gone", true};
    if (input.hasSessionFile) {
        if (!input.session.active && input.session.updatedAt > 0)
            return {"gone", true};
        if (input.session.lastHookEvent == "SessionEnd" && input.session.lastHookAt >= input.session.updatedAt
            && !input.session.nextArmed && input.session.awaited.empty())
            return {"gone", true};
    }
    if (input.needsOwner || input.coolingDown)
        return {"waits", false};
    if (input.hasWorkingTask || input.isRouter)
        return {"works", false};
    if (input.hasSessionFile && input.session.active) {
        if (!input.session.awaited.empty())
            return {"works", false};
        if (!input.session.nextArmed && input.now > 0 && input.session.updatedAt > 0
            && (input.now - input.session.updatedAt) <= ActiveLivenessWindowSeconds)
            return {"works", false};
    }
    return {"quiet", false};
}

bool writeSessionState(const std::string& path, const SessionState& state)
{
    if (path.empty())
        return false;
    std::error_code error;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, error);
        if (!error)
            std::filesystem::permissions(parent, std::filesystem::perms::owner_all, error);
    }
    return Bots::writeFileAtomically(path, toJson(state).dump(2) + "\n", "session");
}

Json handleSessionHook(SessionState& state, const Json& hookJson, const std::string& eventOverride, std::int64_t now,
                       bool runningFallback)
{
    std::string event = cleanToken(eventOverride, MaxEventNameBytes);
    if (event.empty() && hookJson.is_object()) {
        for (const char* key : {"hook_event_name", "hookEventName", "event"}) {
            event = cleanToken(jsonString(hookJson, key), MaxEventNameBytes);
            if (!event.empty())
                break;
        }
        if (event.empty() && (hookJson.contains("terminationReason") || hookJson.contains("fullyIdle")))
            event = "Stop";
    }
    if (hookJson.is_object()) {
        for (const char* key : {"session_id", "sessionId", "conversation_id", "conversationId"}) {
            const std::string sid = cleanToken(jsonString(hookJson, key), MaxSessionIdBytes);
            if (!sid.empty()) {
                state.sessionId = sid;
                break;
            }
        }
    }
    if (!event.empty())
        state.lastHookEvent = event;
    state.lastHookAt = now;
    if (event == "SessionEnd")
        state.nextArmed = false;

    if (event != "Stop")
        return Json::object();

    const bool running =
        (state.active && (state.updatedAt == 0 || (now - state.updatedAt < SessionFreshSeconds))) || runningFallback;
    if (!running || !hookJson.is_object())
        return Json::object();
    if (jsonBool(hookJson, "continuationActive") || jsonBool(hookJson, "stop_hook_active"))
        return Json::object();

    const std::string termination = jsonString(hookJson, "terminationReason");
    const bool fullyIdle = jsonBool(hookJson, "fullyIdle");
    if (termination != "NO_TOOL_CALL" || !fullyIdle)
        return Json::object();

    if (!state.awaited.empty()) {
        std::string refs;
        const std::size_t shown = std::min(state.awaited.size(), MaxShownAwaited);
        for (std::size_t i = 0; i < shown; ++i) {
            if (!refs.empty())
                refs += ", ";
            refs += std::format("channel {} message {}", state.awaited[i].channel, state.awaited[i].message);
        }
        if (state.awaited.size() > shown)
            refs += std::format(" (+{} more)", state.awaited.size() - shown);
        const std::string rearm = state.nextArmed
            ? std::string()
            : (state.lastSeq ? std::format(" Then call discord_next(after={}).", state.lastSeq)
                             : std::string(" Then call discord_next with the last seq."));
        const std::string reason = std::format(
            "You owe an answer to {} Discord {} ({}). Reply with discord_post (with reply_to), discord_quick, or a "
            "terminal discord_react (done, cannot, agreed, unclear).{}",
            state.awaited.size(), state.awaited.size() == 1 ? "message" : "messages", refs, rearm);
        return Json{{"decision", "continue"}, {"reason", reason}};
    }

    if (!state.nextArmed) {
        const std::string reason = state.lastSeq
            ? std::format("Call discord_next(after={}) so you stay listening on Discord.", state.lastSeq)
            : std::string("Call discord_next with the last seq so you stay listening on Discord.");
        return Json{{"decision", "continue"}, {"reason", reason}};
    }

    return Json::object();
}

} // namespace Nocti
