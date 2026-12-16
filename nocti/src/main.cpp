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
#include "Tavi.h"
#include "Tasks.h"
#include "Version.h"

#include <cerrno>
#include <cstdio>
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
    // The command modes (tasks, status, check, ask-hook, usage, cooldown) are no bot: no env file, no session.
    if (const auto status = runCli(std::vector<std::string>(argv + 1, argv + argc), std::cin, std::cout, std::cerr))
        return *status;
    std::string envPath;
    std::string id = DefaultBot;
    bool forceActive = false;
    bool daemon = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--version") {
            std::printf("nocti %s\n", Version);
            return 0;
        }
        if (argument == "--env" && i + 1 < argc)
            envPath = argv[++i];
        else if (argument == "--bot" && i + 1 < argc)
            id = argv[++i];
        else if (argument == "--active")
            forceActive = true;
        else if (argument == "--daemon")
            daemon = true;
    }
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
        config = loadConfig(envPath.empty() ? defaultEnvPath(id) : envPath, id);
    } catch (const std::exception& error) {
        Log::info(id, "{}", error.what());
        return 2;
    }
    // A router bot: no session and no MCP client.
    if (daemon)
        return runDaemon(std::move(config));
    const char* activeVar = std::getenv("NOCTI_ACTIVE");
    const SessionActivation session = detectSession(parentArgs(), id, activeVar ? activeVar : "", forceActive);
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
    TaskTools taskTools({instructionsConfig.bot, instructionsConfig.account, agent, instructionsConfig.workRoot,
                         [&bot] {
                             return bot.refusal();
                         },
                         recordBot, VerifierSources{}},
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
    mcp.onInitialized = [&bot, recordBot, &taskTools] {
        bot.start();
        if (!bot.passive()) {
            recordBot();
            // A session that starts with a task shows it in the header of its pane.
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
