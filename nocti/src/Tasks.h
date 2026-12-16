// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

struct sqlite3;

namespace Nocti {

/// A refusal of the task list, said to the caller as it is ("T-4 is not open").
struct TaskError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

/// One task of the shared list.
struct Task
{
    std::int64_t id = 0;
    std::string request;
    std::string directory;
    std::string state = "open"; ///< open, claimed, working, review, done, failed
    std::string bot; ///< the bot it is for, then the bot that has it; empty: any bot
    std::string account; ///< the account of the bot that has it
    std::string size; ///< small, big, or empty when nothing decided
    std::string routeStep; ///< what decided the route: reply, mention, word, rule, model, owner or direct
    std::optional<double> routeProbability; ///< of the model's answer, when the model decided
    std::string source; ///< who opened it: cli, tool or the id of a bot
    std::string origin; ///< where the request came from (a Discord channel and message, as "channel/message")
    std::vector<std::string> prs; ///< its pull requests, as REPO#N
    std::string progress; ///< the bot's short line on where it is
    std::string reason; ///< why it stays open, or why it failed
    bool verify = false; ///< the verifier checks its goals
    int notMetStreak = 0; ///< verifier runs in a row with a goal not met
    bool needsOwner = false; ///< it waits for the owner
    std::int64_t created = 0;
    std::int64_t updated = 0;
    std::int64_t claimed = 0;
    std::int64_t finished = 0;

    /// "T-41".
    std::string name() const;
    bool active() const
    {
        return state != "done" && state != "failed";
    }
};

/// A bot as the list knows it. The lock, the usage and the session are read live, not kept here.
struct BotRow
{
    std::string bot;
    std::string account;
    std::string agent; ///< claude or agy
    std::string roles; ///< NOCTI_TASK_ROLES, as written
    std::string models; ///< NOCTI_MODELS, as written
    std::string stateDir; ///< where its lock and its usage file are
    std::int64_t cooldownUntil = 0;
    std::string cooldownReason;
    std::int64_t seen = 0; ///< when a session of it last started
};

struct Question
{
    std::int64_t id = 0;
    std::int64_t task = 0;
    std::string bot;
    std::string question;
    std::vector<std::string> options;
    std::optional<std::string> answer;
    std::int64_t asked = 0;
    std::int64_t answered = 0;
    bool delivered = false; ///< the bot's session got the answer
};

struct Goal
{
    int position = 0;
    std::string text;
    std::string verdict; ///< met, not met, or empty before a verifier run
    std::string note;
};

struct Report
{
    std::string text;
    std::string bot;
    std::int64_t updated = 0;
};

struct Notice
{
    std::int64_t id = 0;
    std::string kind; ///< cooldown, slot, check, route, usage or task
    std::string text;
    std::int64_t task = 0;
    std::string bot;
    std::int64_t created = 0;
};

struct TaskEvent
{
    std::int64_t at = 0;
    std::int64_t task = 0;
    std::string bot;
    std::string kind;
    std::string detail;
};

/// What `tasks add` and task_open give.
struct NewTask
{
    std::string request;
    std::string directory;
    std::string bot;
    std::string size;
    std::string routeStep;
    std::optional<double> routeProbability;
    std::string source;
    std::string origin;
    bool verify = false;
    /// One task for this source and origin: when a task has both already, the call opens nothing and gives
    /// that task. For the router, which can get one message a second time after a crash.
    bool once = false;
};

/// What task_update changes. An empty field stays as it is.
struct TaskChange
{
    std::string state; ///< working or review
    std::optional<std::string> progress;
    std::optional<std::string> directory;
    std::vector<std::string> prs; ///< added to the task's, each once
};

/// The id of "T-41" or "41"; nothing for another text.
std::optional<std::int64_t> parseTaskName(const std::string& text);

/// ~/.local/state/nocti-shared/tasks.db (XDG_STATE_HOME honored). The process variable NOCTI_TASKS_DB names
/// another file. Throws TaskError when none of the three variables is set.
std::string defaultTasksPath();

/// The settings of the list (`tasks set`), each with its default and the values it takes.
struct ListSetting
{
    std::string key;
    std::string fallback;
    std::string values; ///< for the help and the refusal
};
const std::vector<ListSetting>& listSettings();

/// The shared task list: one SQLite file in WAL mode that every nocti process of the user opens. A claim is
/// one UPDATE that only an open task takes, inside BEGIN IMMEDIATE, so one bot wins. Every other change says
/// what the row must be, so a repeated call changes nothing and reports no error. Each change and its line
/// of the event log are one transaction.
class TaskList
{
public:
    using Now = std::function<std::int64_t()>;

    /// Opens @p path, making its folder (700), the file (600) and the tables. Throws TaskError.
    explicit TaskList(const std::string& path, Now now = {});
    ~TaskList();
    TaskList(const TaskList&) = delete;
    TaskList& operator=(const TaskList&) = delete;

    /// Opens a task. With NewTask::once, a source and an origin that a task has already open nothing, and the
    /// call gives the task that there is.
    Task add(const NewTask& task);
    std::optional<Task> get(std::int64_t id);
    /// "all", "active" (not done and not failed) or "today" (done or failed since @p dayStart).
    std::vector<Task> list(const std::string& filter = "active", std::int64_t dayStart = 0);

    /// Gives an open task to @p bot (state claimed). True when this call claimed it, false when @p bot had it
    /// already. Throws TaskError when another bot has it, when it is for another bot, or when it is not open.
    bool claim(std::int64_t id, const std::string& bot, const std::string& account, const std::string& directory = {});
    /// A change by the bot that has the task. Throws TaskError when @p bot does not have it.
    Task update(std::int64_t id, const std::string& bot, const TaskChange& change);
    /// Ends the task as done or failed. A repeat with the same result changes nothing.
    Task finish(std::int64_t id, const std::string& bot, const std::string& result, const std::string& reason = {});
    /// The hand-off of the router: an open task that has no bot is for @p bot, in @p directory, and its
    /// reason goes. What decided its route stays. A repeat changes nothing. Throws TaskError when the task is
    /// not open, is for another bot, or no longer has the size @p size (the owner routed it since), and when
    /// another task that is not ended is for @p bot.
    Task handOff(std::int64_t id, const std::string& bot, const std::string& directory, const std::string& size);
    /// Undoes a hand-off that the bot never heard of: an open task for @p bot has no bot again, with @p reason.
    /// A task that the bot claimed, or that is for another bot, stays as it is. True when it changed the task.
    bool takeBack(std::int64_t id, const std::string& bot, const std::string& reason);
    /// Why an open task stays open (the directory check, the usage stop). Empty takes the reason away.
    void setReason(std::int64_t id, const std::string& reason);

    // The owner's changes (`nocti tasks`).
    /// big or small. An open task loses its bot, so that the route is decided again.
    Task route(std::int64_t id, const std::string& size);
    /// Gives the task to @p bot: it is open again, for that bot only.
    Task give(std::int64_t id, const std::string& bot);
    /// Ends a task that is not ended as failed, with the reason "canceled".
    Task cancel(std::int64_t id);

    // Questions (task_ask) and their answers.
    Question ask(std::int64_t id, const std::string& bot, const std::string& question,
                 const std::vector<std::string>& options);
    /// Answers the oldest open question of the task. Throws TaskError when it has none.
    Question answer(std::int64_t id, const std::string& text);
    std::vector<Question> questions(std::int64_t id);
    /// The answered questions of @p bot that its session did not get yet.
    std::vector<Question> pendingAnswers(const std::string& bot);
    /// Marks the answer of the question @p question as delivered, after the session got it.
    void markDelivered(std::int64_t question);

    // Goals, the report and the verifier's verdicts.
    void setGoals(std::int64_t id, const std::vector<std::string>& goals);
    std::vector<Goal> goals(std::int64_t id);
    void setReport(std::int64_t id, const std::string& bot, const std::string& text);
    std::optional<Report> report(std::int64_t id);
    /// One verifier run, named @p run: a verdict (met or not met) and a note for each goal, by position. Counts
    /// the runs in a row with a goal not met, and at NotMetAsk of them the task waits for the owner. The same
    /// @p run again changes nothing. Returns the task.
    Task setVerdicts(std::int64_t id, const std::string& run, const std::vector<Goal>& verdicts);
    /// The count of verifier runs in a row with a goal not met at which a task waits for the owner.
    static constexpr int NotMetAsk = 3;

    // Bots.
    /// Records a bot's row at its session's start. The cooldown stays.
    void registerBot(const BotRow& bot);
    std::vector<BotRow> bots();
    std::optional<BotRow> bot(const std::string& id);
    /// Starts a cooldown of @p bot until @p until (0 ends it), with one notice.
    void setCooldown(const std::string& bot, std::int64_t until, const std::string& reason);

    // Notices.
    /// Adds a notice. A notice with a @p key that an open notice has changes nothing.
    /// A notice with a key and a task says why the task waits: it closes when the task gets a bot or ends.
    void notice(const std::string& kind, const std::string& text, std::int64_t task = 0, const std::string& bot = {},
                const std::string& key = {});
    std::vector<Notice> notices(int limit = 50);
    void closeNotice(const std::string& key);

    // Settings.
    /// The value of @p key, or its default. Throws TaskError for a key that listSettings() does not have.
    std::string setting(const std::string& key);
    /// The setting usage-stop as a number from 0 to 100. A stored value that is none counts as the default.
    int usageStop();
    void setSetting(const std::string& key, const std::string& value);

    std::vector<TaskEvent> events(std::int64_t id, int limit = 50);

    /// The tests: runs between a change and its commit (a crash there must leave the row as it was).
    std::function<void()> beforeCommit;

private:
    class Statement;
    class Transaction;
    void exec(const char* sql);
    void log(std::int64_t task, const std::string& bot, const std::string& kind, const std::string& detail);
    Task require(std::int64_t id);
    /// Closes the notices that say why the task @p id waits. Inside the transaction of the change.
    void closeWaitNotices(std::int64_t id);
    std::int64_t now() const;

    std::recursive_mutex m_mutex;
    sqlite3* m_db = nullptr;
    Now m_now;
};

nlohmann::json toJson(const Task& task);
nlohmann::json toJson(const Question& question);
nlohmann::json toJson(const Goal& goal);
nlohmann::json toJson(const Notice& notice);
nlohmann::json toJson(const BotRow& bot);

} // namespace Nocti
