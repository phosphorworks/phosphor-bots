// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Config.h"

#include <algorithm>

#include "Bridge.h"
#include "Card.h"
#include "Files.h"
#include "Outbound.h"
#include "Route.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <utility>

#include <sys/stat.h>

namespace Nocti {

namespace {

const Bots::KnownKeys KnownKeys = {"NOCTI_TOKEN",
                                   "NOCTI_OWNER",
                                   "NOCTI_TRUSTED",
                                   "NOCTI_CHANNELS",
                                   "NOCTI_DIRECT",
                                   "NOCTI_DIRECT_MINUTES",
                                   "NOCTI_GREET_HOURS",
                                   "NOCTI_GREET_PER_HOUR",
                                   "NOCTI_RELAY",
                                   "NOCTI_NAME",
                                   "NOCTI_COMMAND",
                                   "NOCTI_PERSONA",
                                   "NOCTI_ROLES",
                                   "NOCTI_AGENT_CHANNELS",
                                   "NOCTI_AGENT_FLOOR",
                                   "NOCTI_ADMIN_ROLE",
                                   "NOCTI_CARD",
                                   "NOCTI_ACCOUNT",
                                   "NOCTI_TASK_ROLES",
                                   "NOCTI_MODELS",
                                   "NOCTI_TASKS_DB",
                                   "NOCTI_IPC_DIR",
                                   "NOCTI_WORK_ROOT",
                                   "NOCTI_FLEET_REFRESH",
                                   "NOCTI_ROUTE_BOTS",
                                   "NOCTI_ROUTE_MODEL",
                                   "NOCTI_ROUTE_URL",
                                   "NOCTI_ROUTE_ROLES",
                                   "NOCTI_CLAUDE_CONFIG_DIR",
                                   "NOCTI_PREHARNESS_RULES",
                                   "NOCTI_BRIDGE_URL",
                                   "NOCTI_BRIDGE_SECRET",
                                   "NOCTI_ROUTE_SCORE"};

/// The roles a bot can take in a task (NOCTI_TASK_ROLES, and the names of NOCTI_MODELS).
const std::set<std::string, std::less<>> TaskRoles = {"lead", "worker", "reviewer", "verifier"};

/// The id of a model: 1 to 100 ASCII letters, digits, '-', '_', '.' and ':'.
bool validModel(const std::string& model)
{
    if (model.empty() || model.size() > 100)
        return false;
    for (const char c : model)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == ':'))
            return false;
    return true;
}

[[noreturn]] void fail(const std::string& what)
{
    throw std::runtime_error(what);
}

std::string environment(const char* name)
{
    const char* value = std::getenv(name);
    return value ? value : "";
}

std::string home()
{
    const std::string value = environment("HOME");
    if (value.empty())
        fail("HOME is not set");
    return value;
}

/// Discord's rule for a command's name, kept to ASCII.
bool validCommand(const std::string& command)
{
    if (command.empty() || command.size() > 32)
        return false;
    for (const char c : command)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return false;
    return true;
}

/// A name that cannot ping, format or break a line: 1 to 32 bytes.
bool validName(const std::string& name)
{
    if (name.empty() || name.size() > 32 || name.front() == ' ' || name.back() == ' ')
        return false;
    for (const char c : name)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == '@' || c == '#' || c == ':' || c == '`'
            || c == '<' || c == '>' || c == '{' || c == '}' || c == '*' || c == '_' || c == '~' || c == '|')
            return false;
    return true;
}

} // namespace

bool validBot(const std::string& bot)
{
    if (bot.empty() || bot.size() > 32 || bot.front() == '-')
        return false;
    for (const char c : bot)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return false;
    return true;
}

std::map<std::string, std::string> parseEnvText(const std::string& text)
{
    std::map<std::string, std::string> out;
    std::size_t at = 0;
    int number = 0;
    while (at < text.size()) {
        const auto end = text.find('\n', at);
        const std::string line = trim(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
        at = end == std::string::npos ? text.size() : end + 1;
        ++number;
        if (line.empty() || line.front() == '#')
            continue;
        const auto equals = line.find('=');
        if (equals == std::string::npos || equals == 0)
            fail(std::format("line {}: not NAME=VALUE", number));
        const std::string key = trim(line.substr(0, equals));
        std::string value = trim(line.substr(equals + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            value = value.substr(1, value.size() - 2);
        if (out.contains(key))
            fail(std::format("line {}: {} is set twice", number, key));
        out[key] = value;
    }
    return out;
}

Config parseConfig(const std::map<std::string, std::string>& values, const std::string& bot)
{
    if (!validBot(bot))
        fail(std::format("--bot: \"{}\" is not 1 to 32 lowercase letters, digits and dashes", bot));
    refuseUnknownKeys(values, "", KnownKeys);
    const auto get = [&](const char* key) {
        return setting(values, key);
    };
    Config config;
    config.bot = bot;
    config.name = bot;
    config.name.front() = char(std::toupper(static_cast<unsigned char>(config.name.front())));
    config.command = bot;
    if (const auto name = get("NOCTI_NAME"); !name.empty()) {
        if (!validName(name))
            settingError(
                "NOCTI_NAME",
                std::format("\"{}\" is not 1 to 32 bytes with no control letter nor any of @#:`<>{{}}*_~|", name));
        config.name = name;
    }
    if (const auto command = get("NOCTI_COMMAND"); !command.empty()) {
        if (!validCommand(command))
            settingError(
                "NOCTI_COMMAND",
                std::format("\"{}\" is not 1 to 32 lowercase letters, digits, dashes and underscores", command));
        config.command = command;
    }
    config.personaPath = get("NOCTI_PERSONA");
    config.cardPath = get("NOCTI_CARD");
    config.token = get("NOCTI_TOKEN");
    if (config.token.empty())
        settingError("NOCTI_TOKEN", "needed, the Discord bot's token");
    const auto owner = parseSnowflake(get("NOCTI_OWNER"));
    if (!owner)
        settingError("NOCTI_OWNER", "needed, the owner's Discord user id");
    config.owner = *owner;
    config.trusted = settingIds("NOCTI_TRUSTED", get("NOCTI_TRUSTED"));
    config.trusted.erase(config.owner);
    config.channels = settingIds("NOCTI_CHANNELS", get("NOCTI_CHANNELS"));
    config.roles = settingIds("NOCTI_ROLES", get("NOCTI_ROLES"));
    config.agentChannels = settingIds("NOCTI_AGENT_CHANNELS", get("NOCTI_AGENT_CHANNELS"));
    if (!config.agentChannels.empty()) // the first as written
        config.firstAgentChannel = *parseSnowflake(words(get("NOCTI_AGENT_CHANNELS")).front());
    if (const auto role = get("NOCTI_ADMIN_ROLE"); !role.empty())
        config.adminRole = settingId("NOCTI_ADMIN_ROLE", role, "role");
    if (const auto direct = get("NOCTI_DIRECT"); !direct.empty())
        config.direct = settingFlag("NOCTI_DIRECT", direct);
    const auto ranged = [&](const char* key, int low, int high, int& into) {
        if (const auto text = get(key); !text.empty())
            into = int(settingNumber(key, text, low, high));
    };
    ranged("NOCTI_DIRECT_MINUTES", 10, 120, config.directMinutes);
    ranged("NOCTI_GREET_HOURS", 1, 720, config.greetHours);
    ranged("NOCTI_GREET_PER_HOUR", 0, 100, config.greetPerHour);
    ranged("NOCTI_AGENT_FLOOR", 0, 100, config.agentFloor);
    if (const auto relay = get("NOCTI_RELAY"); !relay.empty())
        config.relay = settingFlag("NOCTI_RELAY", relay);
    if (const auto account = get("NOCTI_ACCOUNT"); !account.empty()) {
        if (!plainName(account))
            settingError("NOCTI_ACCOUNT",
                         std::format("\"{}\" is not 1 to 100 letters, digits, dashes, underscores and dots", account));
        config.account = account;
    }
    for (const auto& role : words(get("NOCTI_TASK_ROLES"))) {
        if (!TaskRoles.contains(role))
            settingError("NOCTI_TASK_ROLES", std::format("\"{}\" is not lead, worker, reviewer or verifier", role));
        config.taskRoles += (config.taskRoles.empty() ? "" : ",") + role;
    }
    for (const auto& pair : words(get("NOCTI_MODELS"))) {
        const auto equals = pair.find('=');
        const std::string role = pair.substr(0, equals);
        const std::string model = equals == std::string::npos ? std::string() : pair.substr(equals + 1);
        if (!TaskRoles.contains(role) || !validModel(model) || config.models.contains(role))
            settingError(
                "NOCTI_MODELS",
                std::format("\"{}\" is not role=model, with each role (lead, worker, reviewer, verifier) once", pair));
        config.models[role] = model;
        config.modelsText += (config.modelsText.empty() ? "" : ",") + pair;
    }
    config.tasksDb = get("NOCTI_TASKS_DB");
    config.ipcDir = get("NOCTI_IPC_DIR");
    config.workRoot = get("NOCTI_WORK_ROOT");
    config.claudeConfigDir = get("NOCTI_CLAUDE_CONFIG_DIR");
    config.preharnessRules = get("NOCTI_PREHARNESS_RULES");
    const std::string rawBridgeUrl = get("NOCTI_BRIDGE_URL");
    config.bridgeSecretPath = get("NOCTI_BRIDGE_SECRET");
    if (rawBridgeUrl.empty() != config.bridgeSecretPath.empty()) {
        const char* missing = rawBridgeUrl.empty() ? "NOCTI_BRIDGE_URL" : "NOCTI_BRIDGE_SECRET";
        const char* given = rawBridgeUrl.empty() ? "NOCTI_BRIDGE_SECRET" : "NOCTI_BRIDGE_URL";
        settingError(missing,
                     std::format("{} is set and {} is not: the bridge needs both, or neither", given, missing));
    }
    if (!rawBridgeUrl.empty()) {
        const std::string normalized = Bridge::normalizeUrl(rawBridgeUrl);
        if (normalized.empty())
            settingError("NOCTI_BRIDGE_URL",
                         std::format("\"{}\" is not https://host[:port] or loopback http://host[:port] with no path",
                                     rawBridgeUrl));
        config.bridgeUrl = normalized;
    }
    for (const auto& [key, path] : {std::pair{"NOCTI_TASKS_DB", config.tasksDb},
                                    {"NOCTI_IPC_DIR", config.ipcDir},
                                    {"NOCTI_WORK_ROOT", config.workRoot},
                                    {"NOCTI_CLAUDE_CONFIG_DIR", config.claudeConfigDir},
                                    {"NOCTI_PREHARNESS_RULES", config.preharnessRules},
                                    {"NOCTI_BRIDGE_SECRET", config.bridgeSecretPath}})
        if (!path.empty() && path.front() != '/')
            settingError(key, std::format("\"{}\" is not an absolute path", path));
    if (const auto refresh = get("NOCTI_FLEET_REFRESH"); !refresh.empty())
        config.fleetRefresh = settingFlag("NOCTI_FLEET_REFRESH", refresh);
    for (const auto& entry : words(get("NOCTI_ROUTE_BOTS"))) {
        const auto first = entry.find(':');
        const auto second = first == std::string::npos ? first : entry.find(':', first + 1);
        Config::RouteBot worker;
        worker.bot = entry.substr(0, first);
        const auto user =
            second == std::string::npos ? std::nullopt : parseSnowflake(entry.substr(first + 1, second - first - 1));
        worker.agent = second == std::string::npos ? std::string() : entry.substr(second + 1);
        const bool twice = std::any_of(config.routeBots.begin(), config.routeBots.end(), [&](const auto& other) {
            return other.bot == worker.bot || (user && other.user == *user);
        });
        if (!validBot(worker.bot) || !user || (worker.agent != "claude" && worker.agent != "agy") || twice)
            settingError("NOCTI_ROUTE_BOTS",
                         std::format("\"{}\" is not bot:user:agent, with the id of a bot, its Discord user id, and "
                                     "claude or agy, each bot once",
                                     entry));
        worker.user = *user;
        config.routeBots.push_back(std::move(worker));
    }
    config.routeRoles = settingIds("NOCTI_ROUTE_ROLES", get("NOCTI_ROUTE_ROLES"), "role");
    if (const auto model = get("NOCTI_ROUTE_MODEL"); !model.empty()) {
        // A model of Ollama can have a namespace (user/model:tag). The name goes into a JSON body only.
        std::string plain = model;
        std::erase(plain, '/');
        if (!validModel(plain) || model.front() == '/' || model.back() == '/')
            settingError("NOCTI_ROUTE_MODEL",
                         std::format("\"{}\" is not the name of a model: 1 to 100 letters, digits and -_.:/", model));
        config.routeModel = model;
    }
    if (const auto score = get("NOCTI_ROUTE_SCORE"); !score.empty()) {
        // A text of the card of the router: the count of right answers of `nocti route eval`, such as 36/38.
        const bool valid = score.size() <= 16 && std::isdigit(static_cast<unsigned char>(score.front()))
            && score.find_first_not_of("0123456789/.% ") == std::string::npos;
        if (!valid)
            settingError(
                "NOCTI_ROUTE_SCORE",
                std::format("\"{}\" is not a score: 1 to 16 digits, '/', '.', '%' and spaces, a digit first", score));
        config.routeScore = score;
    }
    if (auto url = get("NOCTI_ROUTE_URL"); !url.empty()) {
        // The owner's messages go to this server, so it is on this computer. Its address has no path.
        const auto local = localModelUrl(url);
        if (!local)
            settingError("NOCTI_ROUTE_URL",
                         std::format("\"{}\" is not an address of this computer: http://127.0.0.1, "
                                     "http://localhost or http://[::1], then a port if it has one, and no path",
                                     url));
        config.routeUrl = *local;
    }
    return config;
}

std::string defaultEnvPath(const std::string& bot)
{
    const std::string base = environment("XDG_CONFIG_HOME");
    return std::format("{}/{}/{}.env", base.empty() ? home() + "/.config" : base, bot, bot);
}

Config loadConfig(const std::string& path, const std::string& bot)
{
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0)
        fail(std::format("{}: no such file (see docs/NOCTI.md, Install)", path));
    if (status.st_mode & 077)
        fail(std::format("{}: mode {:o}, which other users may read; chmod 600 it", path, status.st_mode & 0777));
    std::string error;
    const auto text = readFile(path, &error);
    if (!text)
        fail(std::format("{}: {}", path, error));
    Config config;
    try {
        config = parseConfig(parseEnvText(*text), bot);
    } catch (const std::runtime_error& problem) {
        fail(std::format("{}: {}", path, problem.what()));
    }
    if (!config.personaPath.empty()) {
        std::filesystem::path persona = config.personaPath;
        if (persona.is_relative())
            persona = std::filesystem::path(path).parent_path() / persona;
        config.persona = loadPersona(persona.string());
    }
    if (!config.cardPath.empty()) {
        std::filesystem::path card = config.cardPath;
        if (card.is_relative())
            card = std::filesystem::path(path).parent_path() / card;
        const auto cardText = readFile(card.string(), &error);
        if (!cardText)
            fail(std::format("NOCTI_CARD: {}: {}", card.string(), error));
        const std::string introduction = Card::introduction(*cardText);
        if (introduction.empty())
            fail(std::format("NOCTI_CARD: {}: no text to introduce the bot with", card.string()));
        // introduce goes out with no one's check mark, as a direct post does.
        const auto hits = Outbound::check(introduction, config.token, environment("HOME"));
        if (!hits.empty())
            fail(std::format("NOCTI_CARD: {}: its introduction hits the outbound rule {} (line {}, column {})",
                             card.string(), hits[0].rule, hits[0].line, hits[0].column));
        config.card = *cardText;
    }
    if (!config.bridgeSecretPath.empty()) {
        struct stat secretStatus{};
        if (::stat(config.bridgeSecretPath.c_str(), &secretStatus) != 0)
            fail(std::format("NOCTI_BRIDGE_SECRET: {}: no such file", config.bridgeSecretPath));
        if (secretStatus.st_mode & 077)
            fail(std::format("NOCTI_BRIDGE_SECRET: {}: mode {:o}, which other users may read; chmod 600 it",
                             config.bridgeSecretPath, secretStatus.st_mode & 0777));
        const auto secretText = readFile(config.bridgeSecretPath, &error);
        if (!secretText)
            fail(std::format("NOCTI_BRIDGE_SECRET: {}: {}", config.bridgeSecretPath, error));
        const std::string trimmed = trim(*secretText);
        if (trimmed.size() < Bridge::MinSecretLength)
            fail(std::format("NOCTI_BRIDGE_SECRET: {}: holds {} bytes; the secret needs {} or more",
                             config.bridgeSecretPath, trimmed.size(), Bridge::MinSecretLength));
        config.bridgeSecret = trimmed;
    }
    const std::string state = environment("XDG_STATE_HOME");
    const std::string cache = environment("XDG_CACHE_HOME");
    config.stateDir = (state.empty() ? home() + "/.local/state" : state) + "/" + bot;
    config.cacheDir = (cache.empty() ? home() + "/.cache" : cache) + "/" + bot;
    return config;
}

} // namespace Nocti
