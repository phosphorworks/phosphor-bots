// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TaskTools.h"

#include "DirCheck.h"

#include <format>

namespace Nocti {

using Bots::McpServer;
using Bots::ToolError;
using Json = nlohmann::json;

namespace {

std::string textOf(const Json& arguments, const char* key)
{
    const auto it = arguments.find(key);
    if (it == arguments.end() || it->is_null())
        return {};
    if (!it->is_string())
        throw ToolError(std::format("{} is not a text", key));
    return it->get<std::string>();
}

std::vector<std::string> prsOf(const Json& arguments)
{
    std::vector<std::string> prs;
    const auto it = arguments.find("prs");
    if (it == arguments.end() || it->is_null())
        return prs;
    if (!it->is_array())
        throw ToolError("prs is not a list");
    for (const auto& pr : *it) {
        if (!pr.is_string() || pr.get<std::string>().empty() || pr.get<std::string>().size() > 200)
            throw ToolError("a pull request is a text such as REPO#N");
        prs.push_back(pr.get<std::string>());
    }
    return prs;
}

/// What a tool says of a task.
Json answerOf(const Task& task)
{
    Json out = {{"task", task.name()}, {"state", task.state}, {"bot", task.bot}, {"directory", task.directory}};
    if (!task.prs.empty())
        out["prs"] = task.prs;
    if (!task.progress.empty())
        out["progress"] = task.progress;
    if (!task.reason.empty())
        out["reason"] = task.reason;
    return out;
}

} // namespace

std::function<std::shared_ptr<TaskList>()> lazyTaskList(std::string path)
{
    struct Shared
    {
        std::mutex mutex;
        std::shared_ptr<TaskList> list;
    };
    auto shared = std::make_shared<Shared>();
    return [path = std::move(path), shared] {
        const std::lock_guard lock(shared->mutex);
        if (!shared->list)
            shared->list = std::make_shared<TaskList>(path);
        return shared->list;
    };
}

TaskTools::TaskTools(Options options, std::function<std::shared_ptr<TaskList>()> list, Fleet* fleet)
    : m_options(std::move(options))
    , m_open(std::move(list))
    , m_fleet(fleet)
{
}

TaskList& TaskTools::list()
{
    const std::lock_guard lock(m_mutex);
    if (!m_list)
        m_list = m_open();
    return *m_list;
}

std::string TaskTools::agent() const
{
    return m_options.agent ? m_options.agent() : std::string("claude");
}

std::string TaskTools::root()
{
    // NOCTI_WORK_ROOT, else the folder that the list knows, else the check finds it from the directory.
    return m_options.root.empty() ? list().setting("work-root") : m_options.root;
}

std::int64_t TaskTools::taskOf(const Json& arguments) const
{
    const auto id = parseTaskName(textOf(arguments, "task"));
    if (!id)
        throw ToolError("task is the id of a task, such as T-41");
    return *id;
}

void TaskTools::wrote()
{
    if (m_fleet)
        m_fleet->refresh();
}

Json TaskTools::claimChecked(std::int64_t id, const std::string& directory)
{
    const auto before = list().get(id);
    if (!before)
        throw ToolError(std::format("T-{} is not in the task list", id));
    const std::string where = directory.empty() ? before->directory : directory;
    // A bot that has the task already keeps it: the check is for a new claim.
    if (before->state == "open") {
        const DirVerdict verdict = checkDirectory(where, agent(), root());
        if (!verdict.ok) {
            list().setReason(id, verdict.reason);
            wrote();
            throw ToolError(
                std::format("{0} stays open: {1} ({2}). Do not open it again: call task_claim with task {0} and a "
                            "directory that is a worktree of a change set (workspace/tools/change start) or the "
                            "workspace checkout.",
                            before->name(), verdict.reason, where.empty() ? "no directory" : where));
        }
    }
    const bool won = list().claim(id, m_options.bot, m_options.account, directory);
    if (won)
        wrote();
    return answerOf(*list().get(id));
}

Json TaskTools::open(const Json& arguments)
{
    NewTask task;
    task.request = textOf(arguments, "request");
    task.directory = textOf(arguments, "directory");
    task.origin = textOf(arguments, "origin");
    task.bot = m_options.bot;
    task.routeStep = "direct";
    task.source = m_options.bot;
    if (task.request.empty())
        throw ToolError("request is needed: what was asked, in a sentence or two");
    // Every argument is read before the task is made: a wrong one leaves no task.
    const auto prs = prsOf(arguments);
    const Task made = list().add(task);
    wrote();
    Json answer = claimChecked(made.id, {});
    if (prs.empty())
        return answer;
    TaskChange change;
    change.prs = prs;
    return answerOf(list().update(made.id, m_options.bot, change));
}

Json TaskTools::claim(const Json& arguments)
{
    return claimChecked(taskOf(arguments), textOf(arguments, "directory"));
}

Json TaskTools::update(const Json& arguments)
{
    TaskChange change;
    change.state = textOf(arguments, "state");
    if (arguments.contains("progress") && !arguments["progress"].is_null())
        change.progress = textOf(arguments, "progress");
    if (const auto directory = textOf(arguments, "directory"); !directory.empty()) {
        const DirVerdict verdict = checkDirectory(directory, agent(), root());
        if (!verdict.ok)
            throw ToolError(std::format("the directory {} does not pass the check: {}", directory, verdict.reason));
        change.directory = directory;
    }
    change.prs = prsOf(arguments);
    const Task task = list().update(taskOf(arguments), m_options.bot, change);
    wrote();
    return answerOf(task);
}

Json TaskTools::finish(const Json& arguments)
{
    std::string result = textOf(arguments, "result");
    if (result.empty())
        result = "done";
    const Task task = list().finish(taskOf(arguments), m_options.bot, result, textOf(arguments, "reason"));
    wrote();
    return answerOf(task);
}

Json TaskTools::report(const Json& arguments)
{
    const std::string text = textOf(arguments, "text");
    if (text.empty())
        throw ToolError("text is needed: the report of the task");
    if (text.size() > 16000)
        throw ToolError("the report is longer than 16000 bytes: make it shorter");
    const std::int64_t id = taskOf(arguments);
    list().setReport(id, m_options.bot, text);
    wrote();
    return {{"task", std::format("T-{}", id)}, {"report", "kept"}};
}

void TaskTools::registerTools(McpServer& mcp)
{
    const auto wrap = [this](auto method) {
        return [this, method](const Json& arguments) -> Json {
            if (m_options.refusal)
                if (const std::string why = m_options.refusal(); !why.empty())
                    throw ToolError(why);
            if (m_options.started)
                std::call_once(m_started, m_options.started);
            try {
                return (this->*method)(arguments);
            } catch (const TaskError& error) {
                throw ToolError(error.what());
            }
        };
    };
    const Json task = {{"type", "string"}, {"description", "the id of a task, such as T-41"}};
    const Json directory = {{"type", "string"},
                            {"description",
                             "the directory of the work: the worktree of its change set, or the "
                             "workspace checkout for work across repositories"}};
    const Json prs = {{"type", "array"},
                      {"items", {{"type", "string"}}},
                      {"description", "pull requests of the task, each as REPO#N"}};
    mcp.addTool(
        {"task_open",
         "Opens a task in the shared task list for a request that came to this bot directly (a mention, a "
         "reply, a prompt typed in its pane), and claims it. Call it before the work starts, so the list "
         "shows the work. A request that came with a task id has its task already: claim that one.",
         {{"type", "object"},
          {"properties",
           {{"request", {{"type", "string"}, {"description", "what was asked, in a sentence or two"}}},
            {"directory", directory},
            {"origin",
             {{"type", "string"}, {"description", "where it came from: CHANNEL/MESSAGE for a Discord message"}}},
            {"prs", prs}}},
          {"required", {"request", "directory"}}},
         wrap(&TaskTools::open)});
    mcp.addTool(
        {"task_claim",
         "Claims an open task of the shared list for this bot. Of two bots that claim one task, one gets it. "
         "The directory must pass the check, else the task stays open with the reason.",
         {{"type", "object"}, {"properties", {{"task", task}, {"directory", directory}}}, {"required", {"task"}}},
         wrap(&TaskTools::claim)});
    mcp.addTool({"task_update",
                 "Updates a task this bot has: its state (working, or review while its pull requests wait), a short "
                 "progress line, its pull requests, its directory.",
                 {{"type", "object"},
                  {"properties",
                   {{"task", task},
                    {"state", {{"type", "string"}, {"enum", {"working", "review"}}}},
                    {"progress", {{"type", "string"}, {"description", "one short line on where the work is"}}},
                    {"prs", prs},
                    {"directory", directory}}},
                  {"required", {"task"}}},
                 wrap(&TaskTools::update)});
    mcp.addTool({"task_finish",
                 "Ends a task this bot has: done, or failed with the reason.",
                 {{"type", "object"},
                  {"properties",
                   {{"task", task},
                    {"result", {{"type", "string"}, {"enum", {"done", "failed"}}}},
                    {"reason", {{"type", "string"}, {"description", "for failed: why, in a sentence"}}}}},
                  {"required", {"task"}}},
                 wrap(&TaskTools::finish)});
    mcp.addTool({"task_report",
                 "Keeps the report of a task this bot has: what was done and how it was verified. A task has one "
                 "report, and a new one replaces it.",
                 {{"type", "object"},
                  {"properties", {{"task", task}, {"text", {{"type", "string"}}}}},
                  {"required", {"task", "text"}}},
                 wrap(&TaskTools::report)});
}

} // namespace Nocti
