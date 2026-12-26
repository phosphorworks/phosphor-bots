// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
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
    std::string verifyRun; ///< the name of the last verifier run
    std::string verifyState; ///< of the last run: met, not met, failed (no valid verdict), or empty before a run
    std::string verifyReason; ///< for failed: why the check gave no verdict
    std::string verifyBot; ///< the bot whose account ran the last run
    std::int64_t verifyAt = 0; ///< when the last run ended
    std::int64_t created = 0;
    std::int64_t updated = 0;
    std::int64_t claimed = 0;
    std::int64_t finished = 0;
    std::string umbrella; ///< target umbrella name (e.g. phosphor-works, example-org)
    std::string spawnState; ///< '', pending, spawning, running, blocked_quota, blocked_slots, failed, exited
    std::int64_t workerPane = 0; ///< Afterglow pane ID of the spawned worker, or 0
    std::string workerSession; ///< mux session name when spawned detached or hidden
    int spawnAttempts = 0; ///< count of auto-spawn attempts for this task
    bool dispatchAssigned = false; ///< true when bot was assigned by dispatch lease, not owner/router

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
    /// The configuration directory of its Claude Code sessions, for a verifier run on its account. It is a
    /// path, or `default` for the default directory of Claude Code. Empty when no session recorded it yet.
    std::string configDir;
};

/// A registered local or remote machine in the fleet inventory.
struct SystemRow
{
    std::string name = {};
    std::string host = {};
    std::string kind = "other"; ///< desktop, laptop, server, gpu-builder, arm64 or other
    std::string arch = {};
    std::string gpu = {};
    int slots = 1;
    std::vector<std::string> tags = {};
    std::string status = "online"; ///< online, offline or busy
    std::string notes = {};
    std::int64_t updatedAt = 0;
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

/// What an answer did (TaskList::answerQuestion).
struct AnswerOutcome
{
    /// answered: this call answered the question. repeat: the question has this answer already. gone: no
    /// question waits for it. Only answered changes the list.
    std::string result;
    std::string reason; ///< for repeat and gone: what to say
    std::optional<Question> question; ///< The question that has the answer. None for gone.
};

/// A call that a rule of the ask hook stopped for the owner (AskRules.h), until the session goes on.
struct AskRecord
{
    std::int64_t id = 0;
    std::string bot;
    std::string session; ///< the id of the client's session, which names its requests in a view
    std::string directory;
    std::string command; ///< the command line of the call, as the hook cut it
    std::string reason; ///< the reason of the rule
    std::int64_t created = 0;
    std::string call; ///< The id that the client gave the call (`tool_use_id`). Empty when it gave none.
    std::string agent; ///< The id of the subagent that made the call (`agent_id`). Empty for the main agent.
};

struct Goal
{
    int position = 0;
    std::string text;
    std::string verdict; ///< met, not met, or empty before a verifier run
    std::string note;
};

/// What a verifier run read at its start. The list takes the result of the run only when the task still has
/// these goals and still opts in. So a run never gives the goals of another set a verdict.
struct RunBasis
{
    std::vector<std::string> goals; ///< the texts of the goals, by position
    std::int64_t reportAt = 0; ///< Report::updated of the report that it read. 0 with no report.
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
    std::string key; ///< What names it among the open notices. Empty for a notice that has no name.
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
    std::string umbrella = {}; ///< optional target umbrella name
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

/// Live Afterglow panes and mux sessions used to reconcile active workers.
/// When a `*Known` flag is false, that dimension is unavailable and reconciliation keeps workers
/// tracked by it.
struct LiveInventory
{
    bool panesKnown = false;
    std::set<std::int64_t> panes = {};
    bool sessionsKnown = false;
    std::set<std::string> sessions = {};
};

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
    /// The count of the tasks that @p source opened since @p since, such as the tasks of a router today.
    std::int64_t countOpenedBy(const std::string& source, std::int64_t since);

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
    /// Default TTL (seconds) of a `spawning` lease before dispatch reconciliation expires it.
    static constexpr std::int64_t SpawnLeaseSeconds = 60;
    /// Default grace window (seconds) after worker state update before live reconciliation may reap it.
    static constexpr std::int64_t SpawnGraceSeconds = 30;

    /// Atomically leases an open task for worker auto-spawn inside BEGIN IMMEDIATE, enforcing @p maxWorkersCap
    /// (or the max-workers setting when <= 0). Returns true if leased.
    bool leaseForDispatch(std::int64_t id, const std::string& bot, const std::string& umbrella,
                          const std::string& directory, std::int64_t leaseSeconds = SpawnLeaseSeconds,
                          int maxWorkersCap = 0);
    /// Releases an active `spawning` lease on open task @p id to @p nextState (`pending`, `failed`, or empty)
    /// inside one transaction, clearing worker pane/session (and dispatch-assigned bot on retry). When
    /// @p expectedBot is non-empty, changes nothing if the lease belongs to another bot. Idempotent: returns
    /// false and changes nothing when @p id is not an open task in `spawning`.
    bool releaseSpawnLease(std::int64_t id, const std::string& nextState = "pending", const std::string& reason = {},
                           const std::string& expectedBot = {});
    /// Expires stale `spawning` leases older than @p leaseSeconds inside one transaction, transitioning them
    /// back to `pending` and clearing dispatch-assigned bots so they cannot deadlock `max-workers`. Returns count
    /// expired.
    int expireStaleSpawningLeases(std::int64_t leaseSeconds = SpawnLeaseSeconds);
    /// Records the spawned worker pane/session and spawn_state for a task.
    Task recordWorker(std::int64_t id, std::int64_t pane, const std::string& session, const std::string& spawnState,
                      const std::string& reason = {});
    /// Marks every active task whose worker_pane matches @p pane as `exited` in one transaction, clearing
    /// worker_pane and worker_session and logging an event for each. Idempotent: returns empty when none match.
    std::vector<Task> markWorkerPaneExited(std::int64_t pane, const std::string& reason = {});
    /// Reconciles active workers' pane and mux session against @p live inside one transaction. Any worker whose
    /// pane and mux session are both confirmed absent from @p live (and whose updated timestamp is past
    /// @p graceSeconds) is marked `exited` with an event-log entry. Returns the tasks marked exited.
    std::vector<Task> reconcileWorkers(const LiveInventory& live, std::int64_t graceSeconds = SpawnGraceSeconds);
    /// Marks an open task's spawn_state (blocked_quota, blocked_slots, failed) and optional reason.
    void markSpawnBlocked(std::int64_t id, const std::string& spawnState, const std::string& reason = {});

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
    /// Answers a question of the task: the question @p question, or with 0 its one open question. It is safe to
    /// repeat, and it never throws for a question that is gone: the same answer again is a repeat, and an
    /// answer for a question that has another answer, or for a task that ended or has no open question, changes
    /// nothing and says so. Throws TaskError for a task or a question that the list does not have. With 0, it
    /// also throws for a task with more than one open question, because a repeat would answer the next question.
    AnswerOutcome answerQuestion(std::int64_t id, const std::string& text, std::int64_t question = 0);
    std::vector<Question> questions(std::int64_t id);
    /// The questions with no answer of the tasks that did not end, the oldest first.
    std::vector<Question> openQuestions();
    /// The answered questions that the session of @p bot did not get yet: those of the tasks that @p bot has now.
    std::vector<Question> pendingAnswers(const std::string& bot);
    /// Marks the answer of the question @p question as delivered, after the session got it.
    void markDelivered(std::int64_t question);

    // Goals, the report and the verifier's verdicts.
    /// With @p verify, the task also opts in to the verifier or leaves it (setVerify), in the same transaction.
    void setGoals(std::int64_t id, const std::vector<std::string>& goals, std::optional<bool> verify = {});
    std::vector<Goal> goals(std::int64_t id);
    void setReport(std::int64_t id, const std::string& bot, const std::string& text);
    std::optional<Report> report(std::int64_t id);
    /// One verifier run, named @p run: a verdict (met or not met) and a note for each goal, by position. Counts
    /// the runs in a row with a goal not met, and at NotMetAsk of them the task waits for the owner. The same
    /// @p run again changes nothing. Returns the task.
    /// @p verifier is the bot whose account ran it. With @p basis, the run writes nothing when the goals changed
    /// since it read them, or when the task left the verifier. The task then comes back as it is, with another
    /// Task::verifyRun than @p run.
    Task setVerdicts(std::int64_t id, const std::string& run, const std::vector<Goal>& verdicts,
                     const std::string& verifier = {}, const RunBasis* basis = nullptr);
    /// The run @p run gave no valid verdict, for @p reason: a failed check. It is never `met`: the verdicts of the
    /// goals and the count of the runs in a row stay as they are. The same @p run again changes nothing.
    /// @p basis as for setVerdicts.
    Task failVerification(std::int64_t id, const std::string& run, const std::string& reason,
                          const std::string& verifier = {}, const RunBasis* basis = nullptr);
    /// Whether the verifier checks the goals of the task (opt-in). A repeat changes nothing.
    Task setVerify(std::int64_t id, bool verify);
    /// The name of the verifier run that checks @p report: one run for each report text.
    static std::string runOf(const Report& report);
    /// The tasks of @p bot that the verifier must check now. Such a task opted in, has goals and a report, and
    /// did not fail. Its report is newer than the report that the last run read. New goals make the report due
    /// again.
    std::vector<Task> verifyDue(const std::string& bot);
    /// The tasks that wait for the owner because NotMetAsk verifier runs in a row had a goal not met. A task
    /// that is done counts too, because the verifier also checks the report of a task that its bot ended.
    std::vector<Task> notMetTasks();
    /// The tasks of @p bot whose last verifier run its session did not hear of yet.
    std::vector<Task> pendingVerdicts(const std::string& bot);
    /// The session heard of the run @p run of the task. A newer run stays to be told.
    void markVerdictTold(std::int64_t id, const std::string& run);
    /// The count of verifier runs in a row with a goal not met at which a task waits for the owner.
    static constexpr int NotMetAsk = 3;

    // Bots.
    /// Records a bot's row at its session's start. The cooldown stays.
    void registerBot(const BotRow& bot);
    std::vector<BotRow> bots();
    std::optional<BotRow> bot(const std::string& id);
    /// Starts a cooldown of @p bot until @p until (0 ends it), with one notice. Each rate-limit error starts the
    /// cooldown again, also with the same end.
    void setCooldown(const std::string& bot, std::int64_t until, const std::string& reason);
    /// Ends the cooldown of @p bot before its time, because the account answered at @p evidence (@p why says how).
    /// Evidence of the first CooldownSettle seconds counts for nothing. False when it changed nothing.
    bool endCooldown(const std::string& bot, std::int64_t evidence, const std::string& why);
    /// An answer that began before the rate-limit error can still make tool calls after it, in a subagent of
    /// the session, and a status line can still show the numbers of the answer before the error.
    static constexpr std::int64_t CooldownSettle = 300;

    // Systems.
    /// Upserts a validated remote or local system record in one transaction.
    SystemRow registerSystem(const SystemRow& system);
    /// Updates the status (and optionally notes) of a registered system in one transaction.
    SystemRow setSystemStatus(const std::string& name, const std::string& status,
                              const std::optional<std::string>& notes = std::nullopt);
    /// Removes a registered system in one transaction. Returns true when a row was deleted.
    bool removeSystem(const std::string& name);
    std::optional<SystemRow> system(const std::string& name);
    /// Lists registered systems ordered by name, optionally filtered by @p kindFilter.
    std::vector<SystemRow> systems(const std::string& kindFilter = {});

    // Notices.
    /// Adds a notice. A notice with a @p key that an open notice has changes nothing.
    /// A notice with a key and a task says why the task waits: it closes when the task gets a bot or ends.
    void notice(const std::string& kind, const std::string& text, std::int64_t task = 0, const std::string& bot = {},
                const std::string& key = {});
    std::vector<Notice> notices(int limit = 50);
    void closeNotice(const std::string& key);
    /// Closes the open notices of @p kind whose key is not in @p keep. Returns the count that it closed.
    int closeNotices(const std::string& kind, const std::vector<std::string>& keep);

    // The calls that a rule of the ask hook stopped for the owner.
    /// Records that @p session of @p bot asks the owner before @p command, for @p reason. @p call is the id
    /// that the client gave the call. A session can wait at more than one call: calls side by side, and the
    /// calls of its subagents. So a record with an id closes no other record. Without an id, the earlier
    /// records of the same agent close. The same call again changes nothing. @p agent is the id of the subagent
    /// that made the call, and empty for the main agent. True when this call made the record.
    bool recordAsk(const std::string& bot, const std::string& session, const std::string& directory,
                   const std::string& command, const std::string& reason, const std::string& call = {},
                   const std::string& agent = {});
    /// The call @p call of @p session ended, so its record closes. With no @p call, all records of the session
    /// close, because the session ended. Returns the count that it closed.
    int settleAsks(const std::string& session, const std::string& call = {});
    /// The turn of one agent of @p session ended: the records of @p agent close, and those of the other agents
    /// stay. An empty @p agent is the main agent. A subagent can still wait at a call when the turn of the main
    /// agent ends. Returns the count that it closed.
    int settleAgentAsks(const std::string& session, const std::string& agent);
    /// The open records that are not older than AskMaxAge, the oldest first.
    std::vector<AskRecord> asks();
    /// After this many seconds a record says nothing: its session ended with no sign.
    static constexpr std::int64_t AskMaxAge = 24 * 3600;

    // Settings.
    /// The value of @p key, or its default. Throws TaskError for a key that listSettings() does not have.
    std::string setting(const std::string& key);
    /// The setting usage-stop as a number from 0 to 100. A stored value that is none counts as the default.
    int usageStop();
    /// Whether auto-spawn is turned on.
    bool autoSpawn();
    /// The setting max-workers as a number from 1 to 8.
    int maxWorkers();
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
    /// Adds @p column to @p table when the table does not have it. Inside the transaction of a migration.
    void addColumn(const std::string& table, const std::string& column, const std::string& definition);
    /// Whether a run that read @p basis may still write its result to the task @p id. Inside a transaction.
    bool basisHolds(std::int64_t id, const RunBasis& basis);
    /// The change of setVerify, with its line of the event log. Inside a transaction.
    void writeVerify(std::int64_t id, bool verify);
    /// answerQuestion(). With @p oldest and no @p question, the oldest of more than one open question.
    AnswerOutcome answerIn(std::int64_t id, const std::string& text, std::int64_t question, bool oldest);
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
nlohmann::json toJson(const AskRecord& ask);
nlohmann::json toJson(const BotRow& bot);
nlohmann::json toJson(const SystemRow& system);

} // namespace Nocti
