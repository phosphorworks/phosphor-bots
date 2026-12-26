// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "McpServer.h"

#include "Log.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <format>

namespace Bots {

using Json = nlohmann::json;

namespace {

constexpr int ParseError = -32700;
constexpr int InvalidRequest = -32600;
constexpr int MethodNotFound = -32601;
constexpr int InvalidParams = -32602;
constexpr int InternalError = -32603;

constexpr std::int64_t DefaultTaskTtlMs = 600'000;
constexpr std::int64_t MinTaskTtlMs = 1'000;
constexpr std::int64_t MaxTaskTtlMs = 86'400'000;
constexpr std::size_t MaxTerminalTasks = 200;

bool identifier(const std::string& key)
{
    return !key.empty() && std::all_of(key.begin(), key.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_';
    });
}

std::string isoNow()
{
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
    ::gmtime_r(&now, &utc);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buf;
}

bool wantsTask2026(const Json& params)
{
    if (!params.contains("_meta") || !params["_meta"].is_object())
        return false;
    const Json& meta = params["_meta"];
    if (meta.contains("io.modelcontextprotocol/tasks"))
        return true;
    if (meta.contains("io.modelcontextprotocol/clientCapabilities")
        && meta["io.modelcontextprotocol/clientCapabilities"].is_object()) {
        const Json& caps = meta["io.modelcontextprotocol/clientCapabilities"];
        if (caps.contains("extensions") && caps["extensions"].is_object()
            && caps["extensions"].contains("io.modelcontextprotocol/tasks"))
            return true;
    }
    return false;
}

const char* taskSupportName(McpServer::TaskSupport support)
{
    switch (support) {
    case McpServer::TaskSupport::Forbidden:
        return "forbidden";
    case McpServer::TaskSupport::Optional:
        return "optional";
    case McpServer::TaskSupport::Required:
        return "required";
    }
    return "forbidden";
}

} // namespace

const std::vector<std::string>& McpServer::protocolVersions()
{
    // Not 2026-07-28: Claude Code registers no channel on it.
    static const std::vector<std::string> versions = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
    return versions;
}

McpServer::McpServer(Options options, std::istream& in, std::ostream& out)
    : m_options(std::move(options))
    , m_in(in)
    , m_out(out)
{
}

McpServer::~McpServer()
{
    m_stopping = true;
    cancelAllTasks();
    joinCalls();
}

void McpServer::addTool(Tool tool)
{
    m_order.push_back(tool.name);
    m_tools[tool.name] = std::move(tool);
}

std::string McpServer::client() const
{
    const std::lock_guard lock(m_clientMutex);
    return m_client;
}

bool McpServer::usesChannel() const
{
    if (!m_options.channel)
        return false;
    const std::string name = client();
    return name.empty() || name == "claude-code";
}

bool McpServer::checkClient(const Json& id, const std::string& clientName)
{
    if (m_options.clients.empty() || m_options.clients.contains(clientName))
        return true;
    Log::info(m_options.name, "refused the client {}", clientName.empty() ? "with no name" : clientName);
    const std::string refused = clientName.empty() ? "a client with no name" : clientName;
    if (m_options.clients.size() == 1) {
        fail(id, InvalidRequest,
             std::format("{} serves {} alone, not {}", m_options.name, *m_options.clients.begin(), refused));
    } else {
        std::string allowed;
        for (const auto& name : m_options.clients)
            allowed += (allowed.empty() ? "" : ", ") + name;
        fail(id, InvalidRequest, std::format("{} serves {} only, not {}", m_options.name, allowed, refused));
    }
    return false;
}

std::string McpServer::instructionsFor(const std::string& clientName) const
{
    if (m_options.instructionsFor)
        return m_options.instructionsFor(clientName);
    return m_options.instructions;
}

void McpServer::markInitialized()
{
    if (!m_initialized) {
        m_initialized = true;
        if (onInitialized)
            onInitialized();
    }
}

void McpServer::write(const Json& message)
{
    const std::string line = message.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    const std::lock_guard lock(m_writeMutex);
    m_out << line;
    m_out.flush();
}

void McpServer::respond(const Json& id, const Json& result)
{
    write({{"jsonrpc", "2.0"}, {"id", id}, {"result", result}});
}

void McpServer::fail(const Json& id, int code, const std::string& message)
{
    write({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}});
}

void McpServer::notify(const std::string& method, const Json& params)
{
    write({{"jsonrpc", "2.0"}, {"method", method}, {"params", params}});
}

void McpServer::channel(const std::string& content, const std::map<std::string, std::string>& meta)
{
    if (!usesChannel())
        return;
    Json attributes = Json::object();
    for (const auto& [key, value] : meta) {
        if (identifier(key) && !value.empty())
            attributes[key] = value;
    }
    notify("notifications/claude/channel", {{"content", content}, {"meta", attributes}});
}

void McpServer::run()
{
    std::string line;
    while (std::getline(m_in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty())
            handleLine(line);
    }
    m_stopping = true;
    cancelAllTasks();
    joinCalls();
}

void McpServer::spawn(std::function<void()> work)
{
    auto done = std::make_shared<std::atomic<bool>>(false);
    const std::lock_guard lock(m_callsMutex);
    // The calls that ended are joined here, so a long session keeps none.
    for (auto it = m_calls.begin(); it != m_calls.end();) {
        if (*it->done) {
            it->thread.join();
            it = m_calls.erase(it);
        } else {
            ++it;
        }
    }
    m_calls.push_back({std::thread([work = std::move(work), done] {
                           work();
                           *done = true;
                       }),
                       done});
}

void McpServer::joinCalls()
{
    std::vector<Call> calls;
    {
        const std::lock_guard lock(m_callsMutex);
        calls.swap(m_calls);
    }
    for (auto& call : calls) {
        if (call.thread.joinable())
            call.thread.join();
    }
}

void McpServer::cancelAllTasks()
{
    bool hadRunning = false;
    {
        const std::lock_guard lock(m_tasksMutex);
        for (const auto& [taskId, task] : m_tasks) {
            if (!task->terminal) {
                *task->cancelled = true;
                task->status = "cancelled";
                task->lastUpdatedAt = isoNow();
                task->finishedAt = std::chrono::steady_clock::now();
                task->terminal = true;
                hadRunning = true;
            }
        }
    }
    m_tasksChanged.notify_all();
    if (hadRunning && onTaskCancel)
        onTaskCancel();
}

void McpServer::pruneTasksLocked()
{
    const auto now = std::chrono::steady_clock::now();
    std::size_t terminalCount = 0;
    for (auto it = m_tasks.begin(); it != m_tasks.end();) {
        const auto& task = it->second;
        if (task->terminal) {
            const auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - task->finishedAt).count();
            if (ageMs >= task->ttlMs) {
                it = m_tasks.erase(it);
                continue;
            }
            ++terminalCount;
        }
        ++it;
    }
    while (terminalCount > MaxTerminalTasks) {
        auto oldest = m_tasks.end();
        for (auto it = m_tasks.begin(); it != m_tasks.end(); ++it) {
            if (it->second->terminal
                && (oldest == m_tasks.end() || it->second->finishedAt < oldest->second->finishedAt))
                oldest = it;
        }
        if (oldest == m_tasks.end())
            break;
        m_tasks.erase(oldest);
        --terminalCount;
    }
}

Json McpServer::taskJson(const Task& task, bool includeResult)
{
    if (task.protocol == TaskProtocol::V2026) {
        Json out = {{"taskId", task.id},
                    {"status", task.status},
                    {"createdAt", task.createdAt},
                    {"lastUpdatedAt", task.lastUpdatedAt},
                    {"ttlMs", task.ttlMs}};
        if (!task.terminal)
            out["pollIntervalMs"] = task.pollIntervalMs;
        if (!task.statusMessage.empty())
            out["statusMessage"] = task.statusMessage;
        if (includeResult && task.terminal) {
            out["resultType"] = task.status;
            if (task.status == "completed")
                out["result"] = task.result;
            else if (task.status == "failed")
                out["error"] = {{"code", task.errorCode ? task.errorCode : InternalError},
                                {"message", task.errorMessage.empty() ? "task failed" : task.errorMessage}};
        }
        return out;
    }
    Json out = {{"taskId", task.id},           {"status", task.status},
                {"createdAt", task.createdAt}, {"lastUpdatedAt", task.lastUpdatedAt},
                {"ttl", task.ttlMs},           {"pollInterval", task.pollIntervalMs}};
    if (!task.statusMessage.empty())
        out["statusMessage"] = task.statusMessage;
    return out;
}

Json McpServer::runToolBody(const std::string& serverName, const Tool& tool, const Json& arguments,
                            const std::atomic<bool>& cancelled, bool& internalFailure, std::string& failureMessage)
{
    internalFailure = false;
    failureMessage.clear();
    try {
        const Json answer = tool.cancelableCall ? tool.cancelableCall(arguments, cancelled) : tool.call(arguments);
        return {{"content",
                 Json::array({{{"type", "text"},
                               {"text",
                                answer.is_string() ? answer.get<std::string>()
                                                   : answer.dump(2, ' ', false, Json::error_handler_t::replace)}}})}};
    } catch (const ToolError& error) {
        return {{"content", Json::array({{{"type", "text"}, {"text", error.what()}}})}, {"isError", true}};
    } catch (const std::exception& error) {
        Log::info(serverName, "{}: {}", tool.name, error.what());
        internalFailure = true;
        failureMessage = error.what();
        return {{"content", Json::array({{{"type", "text"}, {"text", std::string("failed: ") + error.what()}}})},
                {"isError", true}};
    }
}

void McpServer::handleLine(const std::string& line)
{
    const Json message = Json::parse(line, nullptr, false);
    if (message.is_discarded() || !message.is_object()) {
        fail(nullptr, ParseError, "not JSON");
        return;
    }
    const std::string method = message.value("method", "");
    const bool request = message.contains("id");
    const Json id = request ? message["id"] : Json();
    const Json params = message.contains("params") ? message["params"] : Json::object();

    if (method == "server/discover") {
        if (!m_options.tasks) {
            fail(id, MethodNotFound, "no such method: " + method);
            return;
        }
        std::string clientName;
        if (params.contains("_meta") && params["_meta"].is_object()) {
            const Json& meta = params["_meta"];
            if (meta.contains("io.modelcontextprotocol/clientInfo")
                && meta["io.modelcontextprotocol/clientInfo"].is_object())
                clientName = meta["io.modelcontextprotocol/clientInfo"].value("name", std::string());
        }
        // Claude Code registers no channel on 2026-07-28: refuse so it falls back to 2025-11-25 initialize.
        if (m_options.channel && clientName == "claude-code") {
            fail(id, MethodNotFound, "no such method: " + method);
            return;
        }
        if (!checkClient(id, clientName))
            return;
        {
            const std::lock_guard lock(m_clientMutex);
            m_client = clientName;
        }
        Json capabilities = {{"tools", Json::object()},
                             {"extensions", {{"io.modelcontextprotocol/tasks", Json::object()}}}};
        Json result = {
            {"resultType", "complete"},
            {"supportedVersions", Json::array({"2026-07-28"})},
            {"capabilities", capabilities},
            {"_meta",
             {{"io.modelcontextprotocol/serverInfo", {{"name", m_options.name}, {"version", m_options.version}}}}}};
        const std::string text = instructionsFor(clientName);
        if (!text.empty())
            result["instructions"] = text;
        respond(id, result);
        markInitialized();
        return;
    }
    if (method == "initialize") {
        const std::string clientName = params.contains("clientInfo") && params["clientInfo"].is_object()
            ? params["clientInfo"].value("name", std::string())
            : std::string();
        if (!checkClient(id, clientName))
            return;
        {
            const std::lock_guard lock(m_clientMutex);
            m_client = clientName;
        }
        const std::string asked = params.value("protocolVersion", "");
        const auto& versions = protocolVersions();
        const std::string version =
            std::find(versions.begin(), versions.end(), asked) != versions.end() ? asked : versions.front();
        Json capabilities = {{"tools", Json::object()}};
        if (usesChannel()) {
            capabilities["experimental"] = {{"claude/channel", Json::object()}};
            if (m_options.permission)
                capabilities["experimental"]["claude/channel/permission"] = Json::object();
        }
        if (m_options.tasks) {
            capabilities["tasks"] = {{"list", Json::object()},
                                     {"cancel", Json::object()},
                                     {"requests", {{"tools", {{"call", Json::object()}}}}}};
        }
        Json result = {{"protocolVersion", version},
                       {"capabilities", capabilities},
                       {"serverInfo", {{"name", m_options.name}, {"version", m_options.version}}}};
        const std::string text = instructionsFor(clientName);
        if (!text.empty())
            result["instructions"] = text;
        respond(id, result);
        return;
    }
    if (method == "notifications/initialized") {
        markInitialized();
        return;
    }
    if (!request) {
        if (onNotification && !method.empty())
            onNotification(method, params);
        return;
    }
    if (method == "ping") {
        respond(id, Json::object());
        return;
    }
    if (method == "tools/list") {
        Json tools = Json::array();
        for (const auto& name : m_order) {
            const Tool& tool = m_tools[name];
            Json entry = {{"name", tool.name}, {"description", tool.description}, {"inputSchema", tool.inputSchema}};
            if (m_options.tasks && tool.taskSupport != TaskSupport::Forbidden)
                entry["execution"] = {{"taskSupport", taskSupportName(tool.taskSupport)}};
            tools.push_back(std::move(entry));
        }
        respond(id, {{"tools", tools}});
        return;
    }
    if (method == "tools/call") {
        callTool(id, params);
        return;
    }
    if (m_options.tasks) {
        if (method == "tasks/get") {
            taskGet(id, params);
            return;
        }
        if (method == "tasks/result") {
            taskResult(id, params);
            return;
        }
        if (method == "tasks/cancel") {
            taskCancel(id, params);
            return;
        }
        if (method == "tasks/list") {
            taskList(id);
            return;
        }
    }
    fail(id, MethodNotFound, "no such method: " + method);
}

void McpServer::callTool(const Json& id, const Json& params)
{
    const std::string name = params.value("name", "");
    const auto it = m_tools.find(name);
    if (it == m_tools.end()) {
        fail(id, InvalidParams, "no such tool: " + name);
        return;
    }
    const Tool& tool = it->second;
    const Json arguments =
        params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : Json::object();
    const bool want2025 = params.contains("task") && params["task"].is_object();
    const bool want2026 = !want2025 && wantsTask2026(params);
    if (want2025 || want2026) {
        if (!m_options.tasks || tool.taskSupport == TaskSupport::Forbidden) {
            if (want2025) {
                fail(id, InvalidParams, name + " does not support tasks");
                return;
            }
            // Under 2026-07-28 client opt-in is per-request capability: non-task tools run inline.
        } else {
            std::int64_t ttlMs = DefaultTaskTtlMs;
            if (want2025 && params["task"].contains("ttl") && params["task"]["ttl"].is_number_integer())
                ttlMs = std::clamp(params["task"]["ttl"].get<std::int64_t>(), MinTaskTtlMs, MaxTaskTtlMs);
            startTask(id, tool, arguments, want2025 ? TaskProtocol::V2025 : TaskProtocol::V2026, ttlMs);
            return;
        }
    } else if (tool.taskSupport == TaskSupport::Required) {
        fail(id, InvalidParams, name + " requires task execution");
        return;
    }
    spawn([this, id, tool, arguments] {
        const std::atomic<bool> neverCancelled{false};
        bool internalFailure = false;
        std::string failureMessage;
        const Json result =
            runToolBody(m_options.name, tool, arguments, neverCancelled, internalFailure, failureMessage);
        respond(id, result);
    });
}

void McpServer::startTask(const Json& id, const Tool& tool, const Json& arguments, TaskProtocol protocol,
                          std::int64_t ttlMs)
{
    auto task = std::make_shared<Task>();
    task->protocol = protocol;
    task->ttlMs = ttlMs;
    task->createdAt = isoNow();
    task->lastUpdatedAt = task->createdAt;
    Json created;
    {
        const std::lock_guard lock(m_tasksMutex);
        pruneTasksLocked();
        task->id = "task-" + std::to_string(++m_nextTaskId);
        m_tasks[task->id] = task;
        if (protocol == TaskProtocol::V2026) {
            created = taskJson(*task, false);
            created["resultType"] = "task";
        } else {
            created = {{"task", taskJson(*task, false)}};
        }
    }
    respond(id, created);
    spawn([this, tool, arguments, task] {
        bool internalFailure = false;
        std::string failureMessage;
        Json result = runToolBody(m_options.name, tool, arguments, *task->cancelled, internalFailure, failureMessage);
        Json notification;
        bool shouldNotify = false;
        {
            const std::lock_guard lock(m_tasksMutex);
            if (!task->terminal) {
                if (*task->cancelled || m_stopping) {
                    task->status = "cancelled";
                } else if (internalFailure) {
                    task->status = "failed";
                    task->statusMessage = failureMessage;
                    task->errorCode = InternalError;
                    task->errorMessage = failureMessage;
                } else {
                    task->status = "completed";
                    task->result = std::move(result);
                }
                task->lastUpdatedAt = isoNow();
                task->finishedAt = std::chrono::steady_clock::now();
                task->terminal = true;
                if (task->protocol == TaskProtocol::V2025) {
                    notification = taskJson(*task, false);
                    shouldNotify = true;
                }
            }
        }
        m_tasksChanged.notify_all();
        if (shouldNotify && !m_stopping)
            notify("notifications/tasks/status", notification);
    });
}

void McpServer::taskGet(const Json& id, const Json& params)
{
    const std::string taskId = params.value("taskId", "");
    if (taskId.empty()) {
        fail(id, InvalidParams, "taskId is needed");
        return;
    }
    Json snapshot;
    bool found = false;
    {
        const std::lock_guard lock(m_tasksMutex);
        pruneTasksLocked();
        if (const auto it = m_tasks.find(taskId); it != m_tasks.end()) {
            snapshot = taskJson(*it->second, true);
            found = true;
        }
    }
    if (!found) {
        fail(id, InvalidParams, "no such task: " + taskId);
        return;
    }
    respond(id, snapshot);
}

void McpServer::taskResult(const Json& id, const Json& params)
{
    const std::string taskId = params.value("taskId", "");
    if (taskId.empty()) {
        fail(id, InvalidParams, "taskId is needed");
        return;
    }
    std::shared_ptr<Task> task;
    {
        const std::lock_guard lock(m_tasksMutex);
        pruneTasksLocked();
        if (const auto it = m_tasks.find(taskId); it != m_tasks.end())
            task = it->second;
    }
    if (!task) {
        fail(id, InvalidParams, "no such task: " + taskId);
        return;
    }
    spawn([this, id, task] {
        std::string status;
        std::string errorMessage;
        int errorCode = 0;
        Json result;
        {
            std::unique_lock lock(m_tasksMutex);
            m_tasksChanged.wait(lock, [&] {
                return task->terminal || m_stopping;
            });
            status = task->status;
            errorMessage = task->errorMessage;
            errorCode = task->errorCode;
            result = task->result;
        }
        if (status == "completed") {
            result["_meta"] = {{"io.modelcontextprotocol/related-task", {{"taskId", task->id}}}};
            respond(id, result);
        } else if (status == "failed") {
            fail(id, errorCode ? errorCode : InternalError, errorMessage.empty() ? "task failed" : errorMessage);
        } else {
            fail(id, InvalidRequest, "task " + task->id + " was canceled");
        }
    });
}

void McpServer::taskCancel(const Json& id, const Json& params)
{
    const std::string taskId = params.value("taskId", "");
    if (taskId.empty()) {
        fail(id, InvalidParams, "taskId is needed");
        return;
    }
    Json snapshot;
    Json notification;
    bool shouldNotify = false;
    std::string errorMessage;
    {
        const std::lock_guard lock(m_tasksMutex);
        pruneTasksLocked();
        const auto it = m_tasks.find(taskId);
        if (it == m_tasks.end()) {
            errorMessage = "no such task: " + taskId;
        } else if (it->second->terminal) {
            errorMessage = "task " + taskId + " is already " + it->second->status;
        } else {
            const auto& task = it->second;
            *task->cancelled = true;
            task->status = "cancelled";
            task->lastUpdatedAt = isoNow();
            task->finishedAt = std::chrono::steady_clock::now();
            task->terminal = true;
            snapshot = taskJson(*task, true);
            if (task->protocol == TaskProtocol::V2025) {
                notification = taskJson(*task, false);
                shouldNotify = true;
            }
        }
    }
    if (!errorMessage.empty()) {
        fail(id, InvalidParams, errorMessage);
        return;
    }
    m_tasksChanged.notify_all();
    if (onTaskCancel)
        onTaskCancel();
    respond(id, snapshot);
    if (shouldNotify && !m_stopping)
        notify("notifications/tasks/status", notification);
}

void McpServer::taskList(const Json& id)
{
    Json list = Json::array();
    {
        const std::lock_guard lock(m_tasksMutex);
        pruneTasksLocked();
        for (const auto& [taskId, task] : m_tasks)
            list.push_back(taskJson(*task, false));
    }
    respond(id, {{"tasks", list}});
}

} // namespace Bots
