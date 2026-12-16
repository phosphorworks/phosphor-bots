// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Fleet.h"
#include "McpServer.h"
#include "Tasks.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace Nocti {

/// The MCP tools of the shared task list, the same for Claude Code and Antigravity: task_open, task_claim,
/// task_update, task_finish, task_report and task_ask. Each acts as one bot. After a write, Agent Fleet reads its
/// sections again (Fleet::refresh). A claim and the end of a task set the header fields of the bot's pane
/// (Fleet::paneVars).
class TaskTools
{
public:
    struct Options
    {
        std::string bot; ///< the bot's id
        std::string account; ///< NOCTI_ACCOUNT
        /// claude or agy: which setup the directory check asks for. A function, because the client is known
        /// only after the handshake.
        std::function<std::string()> agent;
        std::string root; ///< NOCTI_WORK_ROOT; empty: found from the directory of the task
        /// Why the session may not use the bot's tools now (another session holds the bot); empty when it may.
        std::function<std::string()> refusal;
        /// Called once, at the first tool call of a session that may use the tools: a session that took the bot
        /// over after its start records the bot here.
        std::function<void()> started = {};
    };

    /// @p list opens at the first call, so a bot starts when the file cannot be made. @p fleet may be null.
    TaskTools(Options options, std::function<std::shared_ptr<TaskList>()> list, Fleet* fleet);

    /// The tools, on @p mcp.
    void registerTools(Bots::McpServer& mcp);

    nlohmann::json open(const nlohmann::json& arguments);
    nlohmann::json claim(const nlohmann::json& arguments);
    nlohmann::json update(const nlohmann::json& arguments);
    nlohmann::json finish(const nlohmann::json& arguments);
    nlohmann::json report(const nlohmann::json& arguments);
    /// Sets the header fields of the bot's pane (`agent_x_account`, `agent_x_route` and `agent_x_task`) for the
    /// task that the bot has now, or takes the route and the task away when it has none. The session calls it
    /// at its start, and the tools after a claim and after the end of a task.
    void showTask();
    nlohmann::json ask(const nlohmann::json& arguments);

    /// Gives the session each answer for a task that this bot has now, that the session did not get yet (the
    /// bot's tick calls this). @p tell makes the event: a channel event for Claude Code, and an event of discord_next
    /// for Antigravity. Its text has the task, the question and the answer, and its attributes are kind (answer), task
    /// and question. An answer counts as given after @p tell returned, so a session that ends before that gets it
    /// again. Returns the count. A list that cannot open is logged once, and gives nothing.
    using Tell = std::function<void(const std::string& content, std::map<std::string, std::string> meta)>;
    int deliverAnswers(const Tell& tell);

    /// The limits of a question.
    static constexpr std::size_t QuestionBytes = 2000;
    static constexpr std::size_t MaxOptions = 8;
    static constexpr std::size_t OptionBytes = 200;

private:
    TaskList& list();
    std::int64_t taskOf(const nlohmann::json& arguments) const;
    std::string agent() const;
    std::string root();
    /// Claims @p id after the directory check. A task that fails the check stays open with the reason.
    nlohmann::json claimChecked(std::int64_t id, const std::string& directory);
    void wrote();

    Options m_options;
    std::function<std::shared_ptr<TaskList>()> m_open;
    std::shared_ptr<TaskList> m_list;
    std::mutex m_mutex;
    std::once_flag m_started;
    std::string m_deliverProblem; ///< the last error of deliverAnswers, so that one error is one log line
    Fleet* m_fleet;
};

/// A function that opens the task list at @p path once, and gives the same list after that.
std::function<std::shared_ptr<TaskList>()> lazyTaskList(std::string path);

} // namespace Nocti
