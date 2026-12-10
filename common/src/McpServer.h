// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <istream>
#include <map>
#include <memory>
#include <mutex>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace Bots {

/// A tool's refusal or failure, said to the session as the tool's error.
struct ToolError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

/// An MCP server on stdio for one client (Claude Code or Antigravity),
/// newline-delimited JSON-RPC: the initialize / server/discover handshake,
/// tools, MCP Tasks (2025-11-25 and 2026-07-28 io.modelcontextprotocol/tasks),
/// and the notifications Claude Code takes from a channel
/// (notifications/claude/channel). Each tool call runs on a thread of its own,
/// so a tool that waits never holds the others.
class McpServer
{
public:
    enum class TaskSupport {
        Forbidden,
        Optional,
        Required,
    };

    struct Tool
    {
        std::string name;
        std::string description;
        nlohmann::json inputSchema;
        /// The tool's answer, given to the session as text (JSON dumped when
        /// it is no string); a ToolError is its error.
        std::function<nlohmann::json(const nlohmann::json& arguments)> call;
        /// Whether tools/call may (or must) run as an MCP Task.
        TaskSupport taskSupport = TaskSupport::Forbidden;
        /// Optional cancellation-aware call; used instead of call when set.
        std::function<nlohmann::json(const nlohmann::json& arguments, const std::atomic<bool>& cancelled)>
            cancelableCall = {};
    };

    struct Options
    {
        std::string name;
        std::string version;
        std::string instructions;
        bool channel = false; ///< declares experimental claude/channel
        /// clientInfo names it serves; empty: any. Another is refused at initialize or server/discover.
        std::set<std::string> clients;
        /// declares experimental claude/channel/permission: Claude Code relays
        /// its permission prompts (only for a channel that knows its sender)
        bool permission = false;
        /// advertises MCP Tasks (2025-11-25 capabilities.tasks and 2026-07-28 io.modelcontextprotocol/tasks).
        bool tasks = false;
        /// Optional per-client instructions builder; falls back to instructions when unset.
        std::function<std::string(const std::string& client)> instructionsFor = {};
    };

    /// The protocol revisions initialize speaks, newest first.
    static const std::vector<std::string>& protocolVersions();

    McpServer(Options options, std::istream& in, std::ostream& out);
    ~McpServer();

    void addTool(Tool tool);
    /// The tools added, by name.
    const std::map<std::string, Tool>& tools() const
    {
        return m_tools;
    }
    /// Called once, on the client's notifications/initialized (or after 2026-07-28 server/discover).
    std::function<void()> onInitialized;
    /// Each other notification of the client (method, params), on the reading thread.
    std::function<void(const std::string& method, const nlohmann::json& params)> onNotification;
    /// Called when a running task is canceled or the server stops, so waiting tools can wake at once.
    std::function<void()> onTaskCancel;

    /// The clientInfo.name seen at initialize or server/discover; empty before handshake.
    std::string client() const;
    /// Whether this session uses Claude Code's channel notifications.
    bool usesChannel() const;

    /// Serves until the input ends, then waits for the tool calls still
    /// running (each sees stopping()).
    void run();
    bool stopping() const
    {
        return m_stopping;
    }

    /// A notification to the client, from any thread.
    void notify(const std::string& method, const nlohmann::json& params);
    /// A channel event: @p meta's keys must be identifiers (Claude Code drops
    /// any other); the values strings. Sent only when usesChannel() is true.
    void channel(const std::string& content, const std::map<std::string, std::string>& meta);

    /// One message of the client, for the tests: what run() does with a line.
    void handleLine(const std::string& line);
    /// Waits for the tool calls running now (the tests).
    void joinCalls();

private:
    enum class TaskProtocol {
        V2025,
        V2026,
    };

    struct Task
    {
        std::string id;
        TaskProtocol protocol = TaskProtocol::V2025;
        std::string status = "working"; ///< working, completed, failed, cancelled
        std::string statusMessage;
        std::string createdAt;
        std::string lastUpdatedAt;
        std::int64_t ttlMs = 600'000;
        std::int64_t pollIntervalMs = 1000;
        std::chrono::steady_clock::time_point finishedAt{};
        bool terminal = false;
        nlohmann::json result;
        int errorCode = 0;
        std::string errorMessage;
        std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>>(false);
    };

    bool checkClient(const nlohmann::json& id, const std::string& client);
    std::string instructionsFor(const std::string& client) const;
    void markInitialized();
    void spawn(std::function<void()> work);
    void respond(const nlohmann::json& id, const nlohmann::json& result);
    void fail(const nlohmann::json& id, int code, const std::string& message);
    void write(const nlohmann::json& message);
    void callTool(const nlohmann::json& id, const nlohmann::json& params);
    void startTask(const nlohmann::json& id, const Tool& tool, const nlohmann::json& arguments, TaskProtocol protocol,
                   std::int64_t ttlMs);
    void taskGet(const nlohmann::json& id, const nlohmann::json& params);
    void taskResult(const nlohmann::json& id, const nlohmann::json& params);
    void taskCancel(const nlohmann::json& id, const nlohmann::json& params);
    void taskList(const nlohmann::json& id);
    void cancelAllTasks();
    void pruneTasksLocked();
    static nlohmann::json taskJson(const Task& task, bool includeResult);
    static nlohmann::json runToolBody(const std::string& serverName, const Tool& tool, const nlohmann::json& arguments,
                                      const std::atomic<bool>& cancelled, bool& internalFailure,
                                      std::string& failureMessage);

    Options m_options;
    std::istream& m_in;
    std::ostream& m_out;
    std::mutex m_writeMutex;
    mutable std::mutex m_clientMutex;
    std::string m_client;
    std::map<std::string, Tool> m_tools;
    std::vector<std::string> m_order;
    bool m_initialized = false;
    std::atomic<bool> m_stopping{false};
    struct Call
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::mutex m_callsMutex;
    std::vector<Call> m_calls;
    std::mutex m_tasksMutex;
    std::condition_variable m_tasksChanged;
    std::uint64_t m_nextTaskId = 0;
    std::map<std::string, std::shared_ptr<Task>> m_tasks;
};

} // namespace Bots
