// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Nocti: a Claude Code or Antigravity session on Discord as a bot of its own.
// The client starts it as an MCP server on stdio. --bot names the bot (nocti
// when none); its settings come from ~/.config/<bot>/<bot>.env, or the file
// --env names: docs/NOCTI.md.

#include "Cli.h"
#include "Config.h"
#include "DirCheck.h"
#include "Fleet.h"
#include "Http.h"
#include "Log.h"
#include "McpServer.h"
#include "Nocti.h"
#include "Service.h"
#include "Session.h"
#include "TaskTools.h"
#include "Time.h"
#include "Tavi.h"
#include "Tasks.h"
#include "Version.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
    using namespace Nocti;
    const std::vector<std::string> args(argv + 1, argv + argc);
    // The command modes (tasks, status, check, ask-hook, usage, cooldown, --hook) are no bot: no env file, no session.
    if (const auto status = runCli(args, std::cin, std::cout, std::cerr))
        return *status;
    // --help, --version and a wrong command line end here, before the bot reads its settings or starts a server.
    BotArgs botArgs;
    if (const auto status = readBotArgs(args, botArgs, std::cout, std::cerr))
        return *status;
    const std::string& id = botArgs.bot;
    if (!validBot(id)) {
        Log::info("nocti", "--bot: \"{}\" is not 1 to 32 lowercase letters, digits and dashes", id);
        return 2;
    }
    if (!hideFromDebuggers()) {
        Log::info(id, "could not keep debuggers out: {}", std::strerror(errno));
        return 1;
    }
    Config config;
    try {
        config = loadConfig(botArgs.envPath.empty() ? defaultEnvPath(id) : botArgs.envPath, id);
    } catch (const std::exception& error) {
        Log::info(id, "{}", error.what());
        return 2;
    }
    // A router bot: no session and no MCP client.
    if (botArgs.daemon)
        return runDaemon(std::move(config));
    const char* activeVar = std::getenv("NOCTI_ACTIVE");
    const SessionActivation session = detectSession(parentArgs(), id, activeVar ? activeVar : "", botArgs.active);
    config.channel = session.channel;
    config.pull = session.pull;
    config.harness = session.harness;
    const bool active = config.channel || config.pull;
    const std::string instructions = Bot::instructions(config);
    for (const char* client : {"claude-code", "antigravity-client"}) {
        const std::string text = Bot::instructions(config, client);
        if (text.size() > Bot::MaxInstructions) {
            Log::info(id,
                      "the instructions for {} are {} bytes, and clients cut them at about {}: "
                      "make ## voice {} bytes shorter",
                      client, text.size(), Bot::MaxInstructions, text.size() - Bot::MaxInstructions);
            return 2;
        }
    }
    initHttp();
    std::ios::sync_with_stdio(false);

    const Config instructionsConfig = config;
    McpServer::Options mcpOptions;
    mcpOptions.name = config.bot;
    mcpOptions.version = Version;
    mcpOptions.instructions = instructions;
    mcpOptions.channel = config.channel;
    mcpOptions.clients = {"claude-code", "antigravity-client"};
    mcpOptions.permission = config.channel && config.relay;
    mcpOptions.tasks = true;
    mcpOptions.instructionsFor = [instructionsConfig](const std::string& client) {
        return Bot::instructions(instructionsConfig, client);
    };
    McpServer mcp(std::move(mcpOptions), std::cin, std::cout);
    // What the bot tells Agent Fleet. A report of its state goes only from its pane.
    const char* pane = std::getenv("AFTERGLOW_PANE_ID");
    Fleet fleet(instructionsConfig.fleetRefresh, pane ? pane : "");
    Bot bot(std::move(config), makeCurlTransport(), mcp);
    bot.registerTools();
    bot.onVerdict = [&fleet](bool allow) {
        fleet.report(allow ? "working" : "idle");
    };
    const auto agent = [&mcp, harness = instructionsConfig.harness] {
        return harness == "agy" || mcp.client() == "antigravity-client" ? std::string("agy") : std::string("claude");
    };
    std::string tasksPath = instructionsConfig.tasksDb;
    if (tasksPath.empty()) {
        try {
            tasksPath = defaultTasksPath();
        } catch (const std::exception& problem) {
            Log::info(id, "{}", problem.what());
            return 2;
        }
    }
    const auto taskList = lazyTaskList(tasksPath);
    // The task list knows the bot from its first session on. A list that cannot open does not stop the bot.
    // The configuration directory of this bot's Claude Code sessions: a verifier run on the account of this
    // bot uses it. NOCTI_CLAUDE_CONFIG_DIR names it, else the CLAUDE_CONFIG_DIR of the session that started
    // this process, else it is the default directory of Claude Code.
    std::string claudeDir = instructionsConfig.claudeConfigDir;
    if (const char* fromSession = std::getenv("CLAUDE_CONFIG_DIR"); claudeDir.empty() && fromSession && *fromSession) {
        std::error_code error;
        claudeDir = std::filesystem::absolute(fromSession, error).string();
    }
    claudeDir = recordedConfigDir(claudeDir, std::getenv("HOME") ? std::getenv("HOME") : "");
    const auto recordBot = [&instructionsConfig, taskList, agent, &fleet, claudeDir] {
        // The header of the bot's pane names the account from the start of the session. A row of the Bots
        // section finds the pane by it.
        if (!instructionsConfig.account.empty())
            fleet.paneVars({{"agent_x_account", instructionsConfig.account}});
        // Only a Claude bot has such a directory.
        const std::string configDir = agent() == "claude" ? claudeDir : std::string();
        try {
            const auto list = taskList();
            list->registerBot({instructionsConfig.bot,
                               instructionsConfig.account,
                               agent(),
                               instructionsConfig.taskRoles,
                               instructionsConfig.modelsText,
                               instructionsConfig.stateDir,
                               0,
                               {},
                               0,
                               configDir});
            if (list->setting("work-root").empty()) {
                std::error_code error;
                const std::string root =
                    findWorkRoot(std::filesystem::current_path(error).string(), instructionsConfig.workRoot);
                if (!root.empty())
                    list->setSetting("work-root", root);
            }
        } catch (const std::exception& problem) {
            Log::info(instructionsConfig.bot, "{}", problem.what());
        }
    };
    const char* roleEnv = std::getenv("NOCTI_ROLE");
    const char* taskEnv = std::getenv("NOCTI_TASK_ID");
    const bool workerSession = isWorkerSession(roleEnv ? roleEnv : "", taskEnv ? taskEnv : "");
    const std::optional<std::int64_t> pinnedTask =
        (taskEnv && *taskEnv) ? parseTaskName(taskEnv) : std::optional<std::int64_t>{};
    // A tool call of the session shows that the account of the bot answers: it ends a cooldown that a rate-limit
    // error started before the call.
    const auto worked = [&instructionsConfig, taskList, &fleet] {
        try {
            if (taskList()->endCooldown(instructionsConfig.bot, Bots::unixNow(), "a tool call of the bot"))
                fleet.refresh();
        } catch (const std::exception&) {
            // recordBot logs a list that cannot open. The tool of the call says its own error.
        }
    };
    bot.onCall = worked;
    bot.mailRefusal = [&bot, active, workerSession] {
        return taskToolRefusal(active, workerSession, bot.refusal());
    };
    // Passive workers do not overwrite the primary session's bots row on tool calls. A worker that owns the lock
    // still registers in mcp.onInitialized below.
    TaskTools taskTools({instructionsConfig.bot, instructionsConfig.account, agent, instructionsConfig.workRoot,
                         [&bot, active, workerSession] {
                             return taskToolRefusal(active, workerSession, bot.refusal());
                         },
                         workerSession ? std::function<void()>{} : std::function<void()>(recordBot), VerifierSources{},
                         pinnedTask, worked},
                        taskList, &fleet);
    taskTools.registerTools(mcp);
    // An answer to a question of the bot (task_ask) reaches the session at the next tick.
    bot.onTick = [&bot, &taskTools] {
        const auto tell = [&bot](const std::string& content, std::map<std::string, std::string> meta) {
            bot.tell(content, std::move(meta));
        };
        taskTools.deliverAnswers(tell);
        // The verifier of a task that opted in runs after its report, and its result is an event too.
        taskTools.startVerifier();
        taskTools.deliverVerdicts(tell);
    };
    // Discord hears nothing until the session is initialized.
    mcp.onInitialized = [&bot, recordBot, &taskTools, active, workerSession] {
        bot.start();
        if (!bot.passive()) {
            recordBot();
            // A session that starts with a task shows it in the header of its pane.
            taskTools.showTask();
        } else if (active && workerSession) {
            taskTools.showTask();
        }
    };
    Log::info(id, "{}",
              !bot.passive() ? "up; waiting for the session"
                  : active   ? "up, but another session holds the bot; waiting for it"
                             : "up, but this session does not activate the bot");
    mcp.run();
    bot.stop();
    return 0;
}
