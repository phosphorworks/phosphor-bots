// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TaskTools.h"

#include "DirCheck.h"
#include "Log.h"
#include "Status.h"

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

/// Uses an explicit .nocti-umbrella.json above @p directory when present, else @p fallbackRoot.
std::string checkRootFor(const std::string& directory, const std::string& fallbackRoot)
{
    return findUmbrella(directory).hasManifest ? std::string() : fallbackRoot;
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

TaskTools::~TaskTools()
{
    m_stopVerifier = true;
    if (m_verifier.joinable())
        m_verifier.join();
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

void TaskTools::showTask()
{
    if (!m_fleet)
        return;
    // The header of the bot's pane: the account, what decided the route, and the task. The task is also
    // how a view finds the pane of a task. It is the task that the bot has now, as `nocti status` picks it,
    // not the task of the last call: a bot can end one of two tasks, and a session can start with a task.
    std::optional<Task> task;
    try {
        if (m_options.pinnedTask) {
            if (const auto pinned = list().get(*m_options.pinnedTask); pinned && pinned->active())
                task = pinned;
        } else {
            for (const auto& active : list().list("active"))
                if (active.bot == m_options.bot && active.state != "open") {
                    task = active;
                    break;
                }
        }
    } catch (const std::exception&) {
        return; // a list that cannot open changes no header
    }
    std::string route;
    if (task)
        route = task->size.empty()    ? task->routeStep
            : task->routeStep.empty() ? task->size
                                      : task->size + " by " + task->routeStep;
    m_fleet->paneVars({{"agent_x_account", m_options.account},
                       {"agent_x_route", route},
                       {"agent_x_task", task ? task->name() : std::string()}});
}

Json TaskTools::claimChecked(std::int64_t id, const std::string& directory)
{
    const auto before = list().get(id);
    if (!before)
        throw ToolError(std::format("T-{} is not in the task list", id));
    const std::string where = directory.empty() ? before->directory : directory;
    // A bot that has the task already keeps it: the check is for a new claim.
    if (before->state == "open") {
        const DirVerdict verdict = checkDirectory(where, agent(), checkRootFor(where, root()));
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
    const Task task = *list().get(id);
    showTask();
    return answerOf(task);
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
        const DirVerdict verdict = checkDirectory(directory, agent(), checkRootFor(directory, root()));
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
    showTask();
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
    Json answer = {{"task", std::format("T-{}", id)}, {"report", "kept"}};
    if (const auto task = list().get(id); task && task->verify && !list().goals(id).empty()) {
        bool due = false;
        for (const auto& one : list().verifyDue(m_options.bot))
            due = due || one.id == id;
        answer["next"] = due ? "The verifier checks the goals against the work. Its result comes as an event of the "
                               "kind verdict. A new check needs a new report text."
                             : "The verifier checked this report text already, so no new check starts. A new check "
                               "needs a new report text.";
    }
    return answer;
}

Json TaskTools::ask(const Json& arguments)
{
    const std::string question = textOf(arguments, "question");
    if (question.empty())
        throw ToolError("question is needed: what the owner must decide, in a sentence or two");
    if (question.size() > QuestionBytes)
        throw ToolError(std::format("the question is longer than {} bytes: make it shorter", QuestionBytes));
    std::vector<std::string> options;
    if (const auto it = arguments.find("options"); it != arguments.end() && !it->is_null()) {
        if (!it->is_array())
            throw ToolError("options is not a list");
        if (it->size() > MaxOptions)
            throw ToolError(std::format("a question has {} options at most", MaxOptions));
        for (const auto& option : *it) {
            if (!option.is_string() || option.get<std::string>().empty()
                || option.get<std::string>().size() > OptionBytes)
                throw ToolError(std::format("an option is a text of 1 to {} bytes", OptionBytes));
            options.push_back(option.get<std::string>());
        }
    }
    const std::int64_t id = taskOf(arguments);
    const Question asked = list().ask(id, m_options.bot, question, options);
    wrote();
    return {{"task", std::format("T-{}", id)},
            {"question", asked.id},
            {"state", "asked"},
            {"next",
             "Do not wait for the answer. Go on with the steps that do not need it. The answer comes as "
             "an event of the kind answer with this task and question."}};
}

Json TaskTools::goal(const Json& arguments)
{
    const auto it = arguments.find("goals");
    if (it == arguments.end() || !it->is_array() || it->empty())
        throw ToolError("goals is needed: a list of what must be true when the task is done");
    if (it->size() > MaxGoals)
        throw ToolError(std::format("a task has {} goals at most", MaxGoals));
    std::vector<std::string> goals;
    for (const auto& one : *it) {
        if (!one.is_string() || one.get<std::string>().empty() || one.get<std::string>().size() > GoalBytes)
            throw ToolError(std::format("a goal is a text of 1 to {} bytes", GoalBytes));
        goals.push_back(one.get<std::string>());
    }
    const auto verify = arguments.find("verify");
    if (verify != arguments.end() && !verify->is_null() && !verify->is_boolean())
        throw ToolError("verify is true or false");
    const std::int64_t id = taskOf(arguments);
    const auto task = list().get(id);
    if (!task)
        throw ToolError(std::format("T-{} is not in the task list", id));
    if (task->bot != m_options.bot || task->state == "open" || !task->active())
        throw ToolError(std::format("{} does not have {}", m_options.bot, task->name()));
    list().setGoals(id, goals,
                    verify != arguments.end() && verify->is_boolean() ? std::optional<bool>(verify->get<bool>())
                                                                      : std::nullopt);
    wrote();
    return {{"task", task->name()}, {"goals", goals.size()}, {"verify", list().get(id)->verify}};
}

bool TaskTools::startVerifier()
{
    if (!m_options.verifier || m_verifying.load() || m_stopVerifier.load())
        return false;
    std::vector<Task> due;
    try {
        due = list().verifyDue(m_options.bot);
    } catch (const std::exception&) {
        return false; // deliverAnswers logs a list that cannot open
    }
    if (due.empty())
        return false;
    if (m_verifier.joinable())
        m_verifier.join();
    const std::int64_t id = due.front().id;
    m_verifying = true;
    try {
        m_verifier = std::thread([this, id] {
            runDueVerifier(id);
        });
    } catch (const std::exception& problem) {
        // No thread now: the next tick tries again.
        m_verifying = false;
        Bots::Log::info(m_options.bot, "the verifier of T-{} did not start: {}", id, problem.what());
        return false;
    }
    return true;
}

void TaskTools::runDueVerifier(std::int64_t id)
{
    try {
        // The report can change between the tick and here: the run has the name of the report that it reads.
        const auto report = list().report(id);
        if (report) {
            VerifierSources sources = *m_options.verifier;
            sources.cancel = &m_stopVerifier;
            const VerifyOutcome outcome = runVerifier(list(), id, TaskList::runOf(*report), sources);
            // What ran, never what was said: the reason of a failed check names no text of the task.
            Bots::Log::info(m_options.bot, "the verifier of T-{}: {}{}", id, outcome.result,
                            outcome.result == "failed" ? " (" + outcome.reason + ")" : std::string());
            if (outcome.result != "stopped")
                wrote();
        }
    } catch (const std::exception& problem) {
        Bots::Log::info(m_options.bot, "the verifier of T-{} did not run: {}", id, problem.what());
    }
    m_verifying = false;
}

void TaskTools::joinVerifier()
{
    if (m_verifier.joinable())
        m_verifier.join();
}

int TaskTools::deliverVerdicts(const Tell& tell)
{
    if (!tell)
        return 0;
    try {
        int count = 0;
        for (const auto& task : list().pendingVerdicts(m_options.bot)) {
            const auto goals = list().goals(task.id);
            int met = 0;
            std::string notMet;
            for (const auto& goal : goals) {
                if (goal.verdict == "met")
                    ++met;
                else if (goal.verdict == "not met")
                    notMet += std::format("{}goal {}{}", notMet.empty() ? "" : ", ", goal.position,
                                          goal.note.empty() ? "" : " (" + goal.note + ")");
            }
            std::string text;
            if (task.verifyState == "failed") {
                text = std::format("The verifier could not check {}: {}. No goal counts as met.", task.name(),
                                   task.verifyReason);
            } else {
                text = std::format("The verifier checked {}: {} of {} goals are met.", task.name(), met, goals.size());
                if (!notMet.empty())
                    text +=
                        std::format(" Not met: {}. Correct the work, then send a new report with task_report.", notMet);
                if (task.notMetStreak >= TaskList::NotMetAsk)
                    text += std::format(" This is run {} in a row with a goal not met: the task waits for the owner.",
                                        task.notMetStreak);
            }
            tell(text, {{"kind", "verdict"}, {"task", task.name()}, {"result", task.verifyState}});
            list().markVerdictTold(task.id, task.verifyRun);
            ++count;
        }
        return count;
    } catch (const std::exception&) {
        return 0; // deliverAnswers logs a list that cannot open
    }
}

int TaskTools::deliverAnswers(const Tell& tell)
{
    if (!tell)
        return 0;
    try {
        int count = 0;
        for (const auto& question : list().pendingAnswers(m_options.bot)) {
            const std::string task = std::format("T-{}", question.task);
            tell(std::format("The owner answered the question of {} (\"{}\"): {}", task,
                             cutLine(question.question, 200), question.answer.value_or("")),
                 {{"kind", "answer"}, {"task", task}, {"question", std::to_string(question.id)}});
            list().markDelivered(question.id);
            ++count;
        }
        const std::lock_guard lock(m_mutex);
        m_deliverProblem.clear();
        return count;
    } catch (const std::exception& problem) {
        // What ran or failed, never what was said: the error of the list names no question and no answer.
        const std::lock_guard lock(m_mutex);
        if (m_deliverProblem != problem.what()) {
            m_deliverProblem = problem.what();
            Bots::Log::info(m_options.bot, "the answers of the task list: {}", problem.what());
        }
        return 0;
    }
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
            if (m_options.called)
                m_options.called();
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
    mcp.addTool(
        {"task_goal",
         "Sets the goals of a task this bot has. A goal says what must be true when the task is done, in one "
         "sentence that a reader can check against the work. New goals replace the goals that there are. With verify "
         "true, a verifier on another account checks each goal after task_report, and its result comes as an "
         "event of the kind verdict.",
         {{"type", "object"},
          {"properties",
           {{"task", task},
            {"goals",
             {{"type", "array"},
              {"items", {{"type", "string"}}},
              {"description", "1 to 10 goals, each of 500 bytes at most"}}},
            {"verify",
             {{"type", "boolean"},
              {"description", "true: the verifier checks the goals. false: it does not. Leave it out to keep it"}}}}},
          {"required", {"task", "goals"}}},
         wrap(&TaskTools::goal)});
    mcp.addTool(
        {"task_ask",
         "Asks the owner a question about a task this bot has, and returns at once. The question shows in the "
         "owner's view with its options. Do not wait for the answer and do not guess it: go on with the steps "
         "that do not need it. The answer comes later as an event of the kind answer (a channel event, or an "
         "event of discord_next) with the task and the number of the question. The same open question again "
         "is one question.",
         {{"type", "object"},
          {"properties",
           {{"task", task},
            {"question", {{"type", "string"}, {"description", "what the owner must decide, in a sentence or two"}}},
            {"options",
             {{"type", "array"},
              {"items", {{"type", "string"}}},
              {"description",
               "the answers to choose from: 8 at most, each of 200 bytes at most. Give none for an answer in "
               "words"}}}}},
          {"required", {"task", "question"}}},
         wrap(&TaskTools::ask)});
}

} // namespace Nocti
