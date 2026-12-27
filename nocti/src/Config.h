// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Common.h"
#include "Settings.h"
#include "Persona.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace Nocti {

/// The bot that runs when --bot names none.
inline const std::string DefaultBot = "nocti";

/// The default model of the route, and where Ollama listens.
inline const std::string DefaultRouteModel = "qwen3-route:8b";
inline const std::string DefaultRouteUrl = "http://127.0.0.1:11434";

/// One bot's settings: a line each of its env file (~/.config/<bot>/<bot>.env,
/// mode 600). A key it does not know, a key set twice, an id that is no id or
/// a file others can read stops it, naming what is wrong.
struct Config
{
    std::string bot = DefaultBot; ///< --bot: names its folders, its lock, its status line and its MCP server
    std::string name = "Nocti"; ///< NOCTI_NAME: what it calls itself
    std::string command = "nocti"; ///< NOCTI_COMMAND: its slash command
    std::string personaPath; ///< NOCTI_PERSONA: its persona file, as the env file gives it
    Persona persona; ///< of personaPath; Nocti's when none
    std::string cardPath; ///< NOCTI_CARD: a local copy of its agent card (Markdown), as the env file gives it
    std::string card; ///< of cardPath: what introduce answers from; empty when none
    std::string token; ///< NOCTI_TOKEN: the Discord bot's token
    Snowflake owner = 0; ///< NOCTI_OWNER: who approves each draft and lets a stranger through
    std::set<Snowflake> trusted; ///< NOCTI_TRUSTED: who starts trusted, until /nocti untrust
    std::set<Snowflake> channels; ///< NOCTI_CHANNELS: where it reads and posts; empty: every channel it sees
    std::set<Snowflake> roles; ///< NOCTI_ROLES: whose mention is the bot's; its managed role's is too
    std::set<Snowflake> agentChannels; ///< NOCTI_AGENT_CHANNELS: where agents talk to it; it reads and posts there
    Snowflake firstAgentChannel =
        0; ///< the first of NOCTI_AGENT_CHANNELS as written: where the low-weight question goes
    int agentFloor = 0; ///< NOCTI_AGENT_FLOOR: an agent's weight set below it asks the agent once; 0: never
    Snowflake adminRole = 0; ///< NOCTI_ADMIN_ROLE: the role the low-weight question mentions too
    bool direct = true; ///< NOCTI_DIRECT: 0 makes every post a draft
    int directMinutes = 30; ///< NOCTI_DIRECT_MINUTES: the interval of the posts that take one, 10 to 120
    int greetHours = 24; ///< NOCTI_GREET_HOURS: before a stranger is greeted again, 1 to 720
    int greetPerHour = 10; ///< NOCTI_GREET_PER_HOUR: greetings an hour, everyone together, 0 to 100
    bool relay = false; ///< NOCTI_RELAY: Claude Code's permission prompts go to the owner's DMs too
    std::string account; ///< NOCTI_ACCOUNT: the name of the AI account its sessions use, for the task list
    std::string taskRoles; ///< NOCTI_TASK_ROLES: lead, worker, reviewer and verifier, the roles it takes
    std::map<std::string, std::string> models; ///< NOCTI_MODELS: role=model, the model of each role
    std::string modelsText; ///< NOCTI_MODELS as written
    /// NOCTI_CLAUDE_CONFIG_DIR: the configuration directory of its Claude Code sessions, for a verifier run on its
    /// account. Empty: the CLAUDE_CONFIG_DIR of the session that starts it.
    std::string claudeConfigDir;
    std::string tasksDb; ///< NOCTI_TASKS_DB: the shared task list; empty: defaultTasksPath()
    std::string ipcDir; ///< NOCTI_IPC_DIR: the local IPC mailbox directory; empty: defaultIpcDir()
    std::string workRoot; ///< NOCTI_WORK_ROOT: the folder that holds the repositories; empty: found from a directory
    /// NOCTI_PREHARNESS_RULES: optional JSON rule set file for inbound pre-harness checks; absolute path.
    std::string preharnessRules;
    /// NOCTI_BRIDGE_URL: Fluxcord links service base URL (https://host[:port] or loopback http://...), empty: off.
    std::string bridgeUrl;
    /// NOCTI_BRIDGE_SECRET: absolute path to a 0600 file holding the shared HMAC secret (32+ bytes).
    std::string bridgeSecretPath;
    /// The trimmed HMAC secret read from NOCTI_BRIDGE_SECRET (filled by loadConfig, or set directly in tests).
    std::string bridgeSecret;
    bool fleetRefresh = true; ///< NOCTI_FLEET_REFRESH: 0 leaves Agent Fleet alone after a write to the task list
    /// NOCTI_ROUTE_BOTS: the bots that a router bot gives tasks to, as bot:user:agent (the id of the bot, its
    /// Discord user id, and claude or agy), in the order of the list.
    struct RouteBot
    {
        std::string bot;
        Snowflake user = 0;
        std::string agent;
    };
    std::vector<RouteBot> routeBots;
    std::set<Snowflake> routeRoles; ///< NOCTI_ROUTE_ROLES: roles whose mention is a mention of the worker bots
    std::string routeModel = DefaultRouteModel; ///< NOCTI_ROUTE_MODEL: the model of the route, in Ollama
    std::string routeScore; ///< NOCTI_ROUTE_SCORE: what `nocti route eval` gave for the model, such as 36/38
    /// NOCTI_ROUTE_URL: where Ollama listens. Plain http on this computer only, with no path.
    std::string routeUrl = DefaultRouteUrl;
    std::string stateDir; ///< where its state goes (XDG_STATE_HOME/<bot>)
    bool channel = true; ///< not a key: whether its session loads it as a Claude Code channel (main sets it)
    bool pull = false; ///< not a key: active without a Claude Code channel (Antigravity, NOCTI_ACTIVE or --active)
    std::string harness; ///< not a key: parent harness ("claude", "agy" or empty)
    std::string cacheDir; ///< where attachments go (XDG_CACHE_HOME/<bot>)
};

/// NAME=VALUE lines: blank lines and # comments skipped, values unquoted.
/// Throws std::runtime_error naming the line.
std::map<std::string, std::string> parseEnvText(const std::string& text);

/// Whether @p bot is a bot's id: 1 to 32 lowercase letters, digits and
/// dashes, starting with a letter or a digit.
bool validBot(const std::string& bot);

/// The settings of @p values for @p bot, whose id gives the defaults of the
/// name (capitalized) and the command. Throws std::runtime_error naming the key.
Config parseConfig(const std::map<std::string, std::string>& values, const std::string& bot = DefaultBot);

/// Reads @p path, refusing a file other users may read; reads the persona
/// file and the card (a relative path is in the env file's folder; a card
/// whose introduction hits the outbound rules stops it), and fills the folders
/// from XDG_STATE_HOME, XDG_CACHE_HOME and HOME.
Config loadConfig(const std::string& path, const std::string& bot = DefaultBot);

/// ~/.config/<bot>/<bot>.env (XDG_CONFIG_HOME honored).
std::string defaultEnvPath(const std::string& bot = DefaultBot);

} // namespace Nocti
