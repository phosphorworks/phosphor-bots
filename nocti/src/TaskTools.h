// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Fleet.h"
#include "McpServer.h"
#include "Tasks.h"
#include "Verifier.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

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
        /// With a value, the bot runs the verifier of its tasks that are due (startVerifier). None: it runs none.
        std::optional<VerifierSources> verifier = {};
        /// Optional task ID pinned to this worker session from NOCTI_TASK_ID. When set, showTask() shows only that
        /// task while active and clears the header when it ends.
        std::optional<std::int64_t> pinnedTask = {};
        /// Called at the start of each tool call that the session may make. Only a model that answers calls a tool.
        std::function<void()> called = {};
    };

    /// @p list opens at the first call, so a bot starts when the file cannot be made. @p fleet may be null.
    TaskTools(Options options, std::function<std::shared_ptr<TaskList>()> list, Fleet* fleet);
    /// Stops a verifier run that still runs, and waits for its end.
    ~TaskTools();
    TaskTools(const TaskTools&) = delete;
    TaskTools& operator=(const TaskTools&) = delete;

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
    nlohmann::json goal(const nlohmann::json& arguments);

    /// Starts the verifier for one task of this bot that is due (TaskList::verifyDue), on a thread of its own.
    /// One run at a time: while a run goes on, the call does nothing. The bot's tick calls this. True when it
    /// started a run.
    bool startVerifier();
    /// Waits for the run that goes on (the tests).
    void joinVerifier();
    /// Gives the session the result of each verifier run of a task of this bot that it did not hear of yet, as
    /// an event of the kind verdict with the attributes task and result (met, not met or failed). The bot's
    /// tick calls this. A result counts as told after @p tell returned. Returns the count.
    int deliverVerdicts(
        const std::function<void(const std::string& content, std::map<std::string, std::string> meta)>& tell);

    /// The limits of the goals.
    static constexpr std::size_t MaxGoals = 10;
    static constexpr std::size_t GoalBytes = 500;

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
    /// The thread of startVerifier: one run for the task @p id.
    void runDueVerifier(std::int64_t id);

    Options m_options;
    std::function<std::shared_ptr<TaskList>()> m_open;
    std::shared_ptr<TaskList> m_list;
    std::mutex m_mutex;
    std::once_flag m_started;
    std::thread m_verifier;
    std::atomic<bool> m_verifying{false};
    std::atomic<bool> m_stopVerifier{false};
    std::string m_deliverProblem; ///< the last error of deliverAnswers, so that one error is one log line
    Fleet* m_fleet;
};

/// A function that opens the task list at @p path once, and gives the same list after that.
std::function<std::shared_ptr<TaskList>()> lazyTaskList(std::string path);

} // namespace Nocti
