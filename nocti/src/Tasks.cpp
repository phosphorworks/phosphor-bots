// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Tasks.h"

#include "Time.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iterator>
#include <mutex>
#include <string_view>
#include <utility>

#include <sqlite3.h>

namespace Nocti {

using Json = nlohmann::json;

namespace {

/// The tables of the format 1. PRAGMA user_version holds the format of a file. A file of an older format gets
/// the steps of Migrations up to SchemaVersion at its next open. A file of a newer format is refused, not changed.
constexpr const char* Schema = R"sql(
CREATE TABLE tasks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    request TEXT NOT NULL,
    directory TEXT NOT NULL DEFAULT '',
    state TEXT NOT NULL DEFAULT 'open'
        CHECK (state IN ('open', 'claimed', 'working', 'review', 'done', 'failed')),
    bot TEXT NOT NULL DEFAULT '',
    account TEXT NOT NULL DEFAULT '',
    size TEXT NOT NULL DEFAULT '' CHECK (size IN ('', 'small', 'big')),
    route_step TEXT NOT NULL DEFAULT '',
    route_probability REAL,
    source TEXT NOT NULL DEFAULT '',
    origin TEXT NOT NULL DEFAULT '',
    prs TEXT NOT NULL DEFAULT '[]',
    progress TEXT NOT NULL DEFAULT '',
    reason TEXT NOT NULL DEFAULT '',
    verify INTEGER NOT NULL DEFAULT 0,
    not_met_streak INTEGER NOT NULL DEFAULT 0,
    verify_run TEXT NOT NULL DEFAULT '',
    needs_owner INTEGER NOT NULL DEFAULT 0,
    created INTEGER NOT NULL,
    updated INTEGER NOT NULL,
    claimed INTEGER NOT NULL DEFAULT 0,
    finished INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX tasks_state ON tasks (state);
CREATE TABLE bots (
    bot TEXT PRIMARY KEY,
    account TEXT NOT NULL DEFAULT '',
    agent TEXT NOT NULL DEFAULT '',
    roles TEXT NOT NULL DEFAULT '',
    models TEXT NOT NULL DEFAULT '',
    state_dir TEXT NOT NULL DEFAULT '',
    cooldown_until INTEGER NOT NULL DEFAULT 0,
    cooldown_reason TEXT NOT NULL DEFAULT '',
    seen INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE questions (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    task INTEGER NOT NULL REFERENCES tasks (id),
    bot TEXT NOT NULL DEFAULT '',
    question TEXT NOT NULL,
    options TEXT NOT NULL DEFAULT '[]',
    answer TEXT,
    asked INTEGER NOT NULL,
    answered INTEGER NOT NULL DEFAULT 0,
    delivered INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE goals (
    task INTEGER NOT NULL REFERENCES tasks (id),
    position INTEGER NOT NULL,
    text TEXT NOT NULL,
    verdict TEXT NOT NULL DEFAULT '' CHECK (verdict IN ('', 'met', 'not met')),
    note TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (task, position)
);
CREATE TABLE reports (
    task INTEGER PRIMARY KEY REFERENCES tasks (id),
    text TEXT NOT NULL,
    bot TEXT NOT NULL DEFAULT '',
    updated INTEGER NOT NULL
);
CREATE TABLE notices (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    kind TEXT NOT NULL,
    text TEXT NOT NULL,
    task INTEGER NOT NULL DEFAULT 0,
    bot TEXT NOT NULL DEFAULT '',
    key TEXT NOT NULL DEFAULT '',
    closed INTEGER NOT NULL DEFAULT 0,
    created INTEGER NOT NULL
);
CREATE TABLE settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    at INTEGER NOT NULL,
    task INTEGER NOT NULL DEFAULT 0,
    bot TEXT NOT NULL DEFAULT '',
    kind TEXT NOT NULL,
    detail TEXT NOT NULL DEFAULT ''
);
CREATE INDEX events_task ON events (task);
)sql";

/// Migrations[N - 1] makes the format N + 1 from the format N. Each step is safe to repeat, and it runs in one
/// transaction with the new user_version.
constexpr const char* Migrations[] = {
    // 2: the calls that a rule of the ask hook stopped for the owner.
    R"sql(
CREATE TABLE IF NOT EXISTS asks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    bot TEXT NOT NULL DEFAULT '',
    session TEXT NOT NULL DEFAULT '',
    directory TEXT NOT NULL DEFAULT '',
    command TEXT NOT NULL DEFAULT '',
    reason TEXT NOT NULL,
    call TEXT NOT NULL DEFAULT '',
    created INTEGER NOT NULL,
    closed INTEGER NOT NULL DEFAULT 0
);
)sql",
    // 3: the result of the last verifier run of a task, and the configuration directory of a bot. The columns
    // come from TaskList::addColumn in the constructor, because ALTER TABLE has no IF NOT EXISTS.
    "",
    // 4: the agent of a call that the ask hook stopped (a subagent of the session, or the main agent). A column
    // again.
    "",
    // 5: umbrella, worker auto-spawn state, worker pane/session and attempt counter on tasks.
    "",
    // 6: explicit dispatch_assigned flag on tasks so dispatch-chosen bots stay distinct from owner assignments.
    "",
    // 7: registered fleet systems with machine kind, hardware summary, slots and status.
    R"sql(
CREATE TABLE IF NOT EXISTS systems (
    name TEXT PRIMARY KEY,
    host TEXT NOT NULL,
    kind TEXT NOT NULL CHECK (kind IN ('desktop', 'laptop', 'server', 'gpu-builder', 'arm64', 'other')),
    arch TEXT NOT NULL DEFAULT '',
    gpu TEXT NOT NULL DEFAULT '',
    slots INTEGER NOT NULL DEFAULT 1 CHECK (slots >= 1 AND slots <= 64),
    tags TEXT NOT NULL DEFAULT '[]',
    status TEXT NOT NULL DEFAULT 'online' CHECK (status IN ('online', 'offline', 'busy')),
    notes TEXT NOT NULL DEFAULT '',
    updated_at INTEGER NOT NULL DEFAULT 0
);
)sql",
};
constexpr int SchemaVersion = 1 + int(std::size(Migrations));

/// The columns that a format adds: the format, the table, the column and its definition.
struct NewColumn
{
    int format;
    const char* table;
    const char* column;
    const char* definition;
};
constexpr NewColumn NewColumns[] = {
    {3, "tasks", "verify_state", "TEXT NOT NULL DEFAULT ''"},
    {3, "tasks", "verify_reason", "TEXT NOT NULL DEFAULT ''"},
    {3, "tasks", "verify_bot", "TEXT NOT NULL DEFAULT ''"},
    {3, "tasks", "verify_at", "INTEGER NOT NULL DEFAULT 0"},
    {3, "tasks", "verify_told", "INTEGER NOT NULL DEFAULT 1"},
    {3, "tasks", "verify_report", "INTEGER NOT NULL DEFAULT 0"},
    {3, "bots", "config_dir", "TEXT NOT NULL DEFAULT ''"},
    {4, "asks", "agent", "TEXT NOT NULL DEFAULT ''"},
    {5, "tasks", "umbrella", "TEXT NOT NULL DEFAULT ''"},
    {5, "tasks", "spawn_state", "TEXT NOT NULL DEFAULT ''"},
    {5, "tasks", "worker_pane", "INTEGER NOT NULL DEFAULT 0"},
    {5, "tasks", "worker_session", "TEXT NOT NULL DEFAULT ''"},
    {5, "tasks", "spawn_attempts", "INTEGER NOT NULL DEFAULT 0"},
    {6, "tasks", "dispatch_assigned", "INTEGER NOT NULL DEFAULT 0"},
};

constexpr const char* TaskColumns =
    "id, request, directory, state, bot, account, size, route_step, route_probability, source, origin, prs, "
    "progress, reason, verify, not_met_streak, needs_owner, created, updated, claimed, finished, verify_run, "
    "verify_state, verify_reason, verify_bot, verify_at, umbrella, spawn_state, worker_pane, worker_session, "
    "spawn_attempts, dispatch_assigned";

std::vector<std::string> stringList(const std::string& text)
{
    std::vector<std::string> out;
    const Json parsed = Json::parse(text, nullptr, false);
    if (parsed.is_array())
        for (const auto& item : parsed)
            if (item.is_string())
                out.push_back(item.get<std::string>());
    return out;
}

bool validSize(const std::string& size)
{
    return size.empty() || size == "small" || size == "big";
}

constexpr std::size_t MaxSystemNameBytes = 64;
constexpr std::size_t MaxSystemHostBytes = 253;
constexpr std::size_t MaxSystemArchBytes = 64;
constexpr std::size_t MaxSystemGpuBytes = 128;
constexpr std::size_t MaxSystemNotesBytes = 512;
constexpr std::size_t MaxSystemTags = 16;
constexpr std::size_t MaxSystemTagBytes = 64;

bool validSystemName(std::string_view name)
{
    if (name.empty() || name.size() > MaxSystemNameBytes)
        return false;
    const auto isLowerAlnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!isLowerAlnum(name.front()))
        return false;
    for (const char c : name)
        if (!isLowerAlnum(c) && c != '.' && c != '_' && c != '-')
            return false;
    return true;
}

bool validSystemHost(std::string_view host)
{
    if (host.empty() || host.size() > MaxSystemHostBytes)
        return false;
    for (const char c : host) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte >= 0x7f)
            return false;
    }
    return true;
}

bool validSystemKind(std::string_view kind)
{
    return kind == "desktop" || kind == "laptop" || kind == "server" || kind == "gpu-builder" || kind == "arm64"
        || kind == "other";
}

bool validSystemStatus(std::string_view status)
{
    return status == "online" || status == "offline" || status == "busy";
}

std::string cleanSystemField(std::string_view raw, std::size_t maxBytes)
{
    std::string out;
    out.reserve(std::min(raw.size(), maxBytes));
    for (const char c : raw) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7f)
            continue;
        out += c;
    }
    const auto first = out.find_first_not_of(' ');
    if (first == std::string::npos)
        return {};
    const auto last = out.find_last_not_of(' ');
    out = out.substr(first, last - first + 1);
    if (out.size() > maxBytes) {
        std::size_t end = maxBytes;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80)
            --end;
        out.resize(end);
    }
    return out;
}

std::vector<std::string> cleanSystemTags(const std::vector<std::string>& rawTags)
{
    if (rawTags.size() > MaxSystemTags)
        throw TaskError(std::format("a system has {} tags at most", MaxSystemTags));
    std::vector<std::string> cleaned;
    cleaned.reserve(rawTags.size());
    for (const auto& raw : rawTags) {
        const std::string tag = cleanSystemField(raw, MaxSystemTagBytes);
        if (tag.empty())
            throw TaskError("a system tag must not be empty");
        if (!std::ranges::contains(cleaned, tag))
            cleaned.push_back(tag);
    }
    return cleaned;
}

} // namespace

std::string Task::name() const
{
    return std::format("T-{}", id);
}

std::optional<std::int64_t> parseTaskName(const std::string& text)
{
    std::string_view digits = text;
    if (digits.starts_with("T-") || digits.starts_with("t-"))
        digits.remove_prefix(2);
    std::int64_t id = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), id);
    if (error != std::errc() || end != digits.data() + digits.size() || id <= 0)
        return std::nullopt;
    return id;
}

std::string defaultTasksPath()
{
    if (const char* named = std::getenv("NOCTI_TASKS_DB"); named && *named)
        return named;
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    if (state && *state)
        return std::string(state) + "/nocti-shared/tasks.db";
    if (!home || !*home)
        throw TaskError("HOME is not set: name the task list with --db or NOCTI_TASKS_DB");
    return std::string(home) + "/.local/state/nocti-shared/tasks.db";
}

const std::vector<ListSetting>& listSettings()
{
    static const std::vector<ListSetting> settings = {
        {"usage-stop", "95", "0 to 100: no new task for a bot at this percentage of a usage window"},
        {"slot-ask", "on", "on or off: the router reports a build slot that one run holds over 15 minutes"},
        {"work-root", "",
         "the folder that holds the repositories, for `nocti status` and the directory check of a claim"},
        {"auto-spawn", "on", "on or off: spawn a fresh worker tab when a task opens and slots and quota allow"},
        {"max-workers", "2", "1 to 8: the most auto-spawned workers that run at once"},
    };
    return settings;
}

/// A prepared statement: bind by position from 1, step, read by column from 0.
class TaskList::Statement
{
public:
    Statement(TaskList& list, const std::string& sql)
        : m_lock(list.m_mutex)
        , m_db(list.m_db)
    {
        if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &m_statement, nullptr) != SQLITE_OK)
            throw TaskError(std::format("the task list: {}", sqlite3_errmsg(m_db)));
    }
    ~Statement()
    {
        sqlite3_finalize(m_statement);
    }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    Statement& bind(const std::string& text)
    {
        sqlite3_bind_text(m_statement, ++m_bound, text.data(), int(text.size()), SQLITE_TRANSIENT);
        return *this;
    }
    Statement& bind(std::int64_t number)
    {
        sqlite3_bind_int64(m_statement, ++m_bound, number);
        return *this;
    }
    Statement& bind(const std::optional<double>& number)
    {
        if (number)
            sqlite3_bind_double(m_statement, ++m_bound, *number);
        else
            sqlite3_bind_null(m_statement, ++m_bound);
        return *this;
    }
    /// True while it has a row.
    bool step()
    {
        const int result = sqlite3_step(m_statement);
        if (result != SQLITE_ROW && result != SQLITE_DONE)
            throw TaskError(std::format("the task list: {}", sqlite3_errmsg(m_db)));
        return result == SQLITE_ROW;
    }
    /// Runs it, and gives the count of the rows it changed.
    int run()
    {
        step();
        return sqlite3_changes(m_db);
    }
    std::string text(int column) const
    {
        const auto* value = sqlite3_column_text(m_statement, column);
        return value
            ? std::string(reinterpret_cast<const char*>(value), size_t(sqlite3_column_bytes(m_statement, column)))
            : std::string();
    }
    std::int64_t number(int column) const
    {
        return sqlite3_column_int64(m_statement, column);
    }
    bool null(int column) const
    {
        return sqlite3_column_type(m_statement, column) == SQLITE_NULL;
    }
    double real(int column) const
    {
        return sqlite3_column_double(m_statement, column);
    }

private:
    std::unique_lock<std::recursive_mutex> m_lock; ///< the tools run on threads of their own, on one connection
    sqlite3* m_db;
    sqlite3_stmt* m_statement = nullptr;
    int m_bound = 0;
};

/// BEGIN IMMEDIATE to COMMIT. Without commit(), the destructor rolls back.
class TaskList::Transaction
{
public:
    explicit Transaction(TaskList& list)
        : m_lock(list.m_mutex)
        , m_list(list)
    {
        m_list.exec("BEGIN IMMEDIATE");
    }
    ~Transaction()
    {
        if (!m_done)
            sqlite3_exec(m_list.m_db, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void commit()
    {
        if (m_list.beforeCommit)
            m_list.beforeCommit();
        m_list.exec("COMMIT");
        m_done = true;
    }

private:
    std::unique_lock<std::recursive_mutex> m_lock;
    TaskList& m_list;
    bool m_done = false;
};

namespace {

Task readTask(const auto& row)
{
    Task task;
    task.id = row.number(0);
    task.request = row.text(1);
    task.directory = row.text(2);
    task.state = row.text(3);
    task.bot = row.text(4);
    task.account = row.text(5);
    task.size = row.text(6);
    task.routeStep = row.text(7);
    if (!row.null(8))
        task.routeProbability = row.real(8);
    task.source = row.text(9);
    task.origin = row.text(10);
    task.prs = stringList(row.text(11));
    task.progress = row.text(12);
    task.reason = row.text(13);
    task.verify = row.number(14) != 0;
    task.notMetStreak = int(row.number(15));
    task.needsOwner = row.number(16) != 0;
    task.created = row.number(17);
    task.updated = row.number(18);
    task.claimed = row.number(19);
    task.finished = row.number(20);
    task.verifyRun = row.text(21);
    task.verifyState = row.text(22);
    task.verifyReason = row.text(23);
    task.verifyBot = row.text(24);
    task.verifyAt = row.number(25);
    task.umbrella = row.text(26);
    task.spawnState = row.text(27);
    task.workerPane = row.number(28);
    task.workerSession = row.text(29);
    task.spawnAttempts = int(row.number(30));
    task.dispatchAssigned = row.number(31) != 0;
    return task;
}

Question readQuestion(const auto& row)
{
    Question question;
    question.id = row.number(0);
    question.task = row.number(1);
    question.bot = row.text(2);
    question.question = row.text(3);
    question.options = stringList(row.text(4));
    if (!row.null(5))
        question.answer = row.text(5);
    question.asked = row.number(6);
    question.answered = row.number(7);
    question.delivered = row.number(8) != 0;
    return question;
}

constexpr const char* QuestionColumns = "id, task, bot, question, options, answer, asked, answered, delivered";

SystemRow readSystem(const auto& row)
{
    SystemRow sys;
    sys.name = row.text(0);
    sys.host = row.text(1);
    sys.kind = row.text(2);
    sys.arch = row.text(3);
    sys.gpu = row.text(4);
    sys.slots = int(row.number(5));
    sys.tags = stringList(row.text(6));
    sys.status = row.text(7);
    sys.notes = row.text(8);
    sys.updatedAt = row.number(9);
    return sys;
}

constexpr const char* SystemColumns = "name, host, kind, arch, gpu, slots, tags, status, notes, updated_at";

} // namespace

TaskList::TaskList(const std::string& path, Now now)
    : m_now(now ? std::move(now) : Now(Bots::unixNow))
{
    std::error_code error;
    const auto folder = std::filesystem::path(path).parent_path();
    if (!folder.empty() && !std::filesystem::exists(folder, error)) {
        std::filesystem::create_directories(folder, error);
        std::filesystem::permissions(folder, std::filesystem::perms::owner_all, error);
    }
    if (sqlite3_open_v2(path.c_str(), &m_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr)
        != SQLITE_OK) {
        const std::string why = m_db ? sqlite3_errmsg(m_db) : "out of memory";
        sqlite3_close(m_db);
        m_db = nullptr;
        throw TaskError(std::format("the task list {}: {}", path, why));
    }
    // The list holds the requests: only the user reads it, also in a folder that others can enter.
    std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, error);
    try {
        // Another process can hold the write lock for a moment: wait for it, up to 5 seconds.
        sqlite3_busy_timeout(m_db, 5000);
        exec("PRAGMA journal_mode = WAL");
        exec("PRAGMA synchronous = NORMAL");
        exec("PRAGMA foreign_keys = ON");
        Transaction transaction(*this);
        int version = 0;
        {
            Statement read(*this, "PRAGMA user_version");
            if (read.step())
                version = int(read.number(0));
        }
        if (version < 0 || version > SchemaVersion)
            throw TaskError(std::format("the task list {} has the format {}, and this nocti reads the format {}", path,
                                        version, SchemaVersion));
        if (version != SchemaVersion) {
            if (version == 0) {
                exec(Schema);
                version = 1;
            }
            for (; version < SchemaVersion; ++version) {
                exec(Migrations[version - 1]);
                for (const auto& column : NewColumns)
                    if (column.format == version + 1)
                        addColumn(column.table, column.column, column.definition);
            }
            exec(std::format("PRAGMA user_version = {}", SchemaVersion).c_str());
        }
        transaction.commit();
    } catch (...) {
        sqlite3_close(m_db);
        m_db = nullptr;
        throw;
    }
}

TaskList::~TaskList()
{
    sqlite3_close(m_db);
}

void TaskList::addColumn(const std::string& table, const std::string& column, const std::string& definition)
{
    {
        Statement has(*this, "SELECT 1 FROM pragma_table_info(?) WHERE name = ?");
        has.bind(table).bind(column);
        if (has.step())
            return;
    }
    // The names are constants of this file: no text of a user reaches this statement.
    exec(std::format("ALTER TABLE {} ADD COLUMN {} {}", table, column, definition).c_str());
}

void TaskList::exec(const char* sql)
{
    char* message = nullptr;
    if (sqlite3_exec(m_db, sql, nullptr, nullptr, &message) != SQLITE_OK) {
        const std::string why = message ? message : "an error";
        sqlite3_free(message);
        throw TaskError(std::format("the task list: {}", why));
    }
}

std::int64_t TaskList::now() const
{
    return m_now();
}

void TaskList::log(std::int64_t task, const std::string& bot, const std::string& kind, const std::string& detail)
{
    Statement(*this, "INSERT INTO events (at, task, bot, kind, detail) VALUES (?, ?, ?, ?, ?)")
        .bind(now())
        .bind(task)
        .bind(bot)
        .bind(kind)
        .bind(detail)
        .run();
}

Task TaskList::require(std::int64_t id)
{
    auto task = get(id);
    if (!task)
        throw TaskError(std::format("T-{} is not in the task list", id));
    return *task;
}

Task TaskList::add(const NewTask& task)
{
    if (task.request.empty())
        throw TaskError("a task needs its request");
    if (!validSize(task.size))
        throw TaskError(std::format("\"{}\" is not big or small", task.size));
    Transaction transaction(*this);
    // One task for one message: a repeat of the same source and origin (after a crash) changes nothing.
    if (task.once && !task.source.empty() && !task.origin.empty()) {
        Statement same(*this, "SELECT id FROM tasks WHERE source = ? AND origin = ? ORDER BY id LIMIT 1");
        same.bind(task.source).bind(task.origin);
        if (same.step())
            return require(same.number(0));
    }
    Statement(*this,
              "INSERT INTO tasks (request, directory, umbrella, bot, size, route_step, route_probability, source, "
              "origin, verify, created, updated) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)")
        .bind(task.request)
        .bind(task.directory)
        .bind(task.umbrella)
        .bind(task.bot)
        .bind(task.size)
        .bind(task.routeStep)
        .bind(task.routeProbability)
        .bind(task.source)
        .bind(task.origin)
        .bind(std::int64_t(task.verify))
        .bind(now())
        .bind(now())
        .run();
    const std::int64_t id = sqlite3_last_insert_rowid(m_db);
    log(id, task.bot, "opened", task.source);
    transaction.commit();
    return require(id);
}

std::optional<Task> TaskList::get(std::int64_t id)
{
    Statement read(*this, std::format("SELECT {} FROM tasks WHERE id = ?", TaskColumns));
    read.bind(id);
    if (!read.step())
        return std::nullopt;
    return readTask(read);
}

std::vector<Task> TaskList::list(const std::string& filter, std::int64_t dayStart)
{
    std::string where;
    if (filter == "active")
        where = "WHERE state NOT IN ('done', 'failed')";
    else if (filter == "today")
        where = "WHERE state IN ('done', 'failed') AND finished >= ?";
    else if (filter != "all")
        throw TaskError(std::format("\"{}\" is not all, active or today", filter));
    Statement read(*this, std::format("SELECT {} FROM tasks {} ORDER BY id", TaskColumns, where));
    if (filter == "today")
        read.bind(dayStart);
    std::vector<Task> out;
    while (read.step())
        out.push_back(readTask(read));
    return out;
}

std::int64_t TaskList::countOpenedBy(const std::string& source, std::int64_t since)
{
    Statement read(*this, "SELECT COUNT(*) FROM tasks WHERE source = ? AND created >= ?");
    read.bind(source).bind(since);
    return read.step() ? read.number(0) : 0;
}

bool TaskList::claim(std::int64_t id, const std::string& bot, const std::string& account, const std::string& directory)
{
    if (bot.empty())
        throw TaskError("a claim needs the bot");
    Transaction transaction(*this);
    // Only an open task that is for this bot, or for any bot, takes the claim: of two bots, one wins.
    const int changed =
        Statement(*this,
                  "UPDATE tasks SET state = 'claimed', bot = ?1, account = ?2, dispatch_assigned = 0, "
                  "directory = CASE WHEN ?3 = '' THEN directory ELSE ?3 END, reason = '', claimed = ?4, updated = ?4 "
                  "WHERE id = ?5 AND state = 'open' AND (bot = '' OR bot = ?1)")
            .bind(bot)
            .bind(account)
            .bind(directory)
            .bind(now())
            .bind(id)
            .run();
    if (changed == 1) {
        closeWaitNotices(id);
        log(id, bot, "claimed", account);
        transaction.commit();
        return true;
    }
    const Task task = require(id);
    if (task.bot == bot && task.state != "open" && task.active())
        return false; // a repeat: this bot has it
    if (task.state == "open")
        throw TaskError(std::format("{} is for {}", task.name(), task.bot));
    if (!task.active())
        throw TaskError(std::format("{} is {}", task.name(), task.state));
    throw TaskError(std::format("{} has {}", task.bot, task.name()));
}

Task TaskList::update(std::int64_t id, const std::string& bot, const TaskChange& change)
{
    if (!change.state.empty() && change.state != "working" && change.state != "review")
        throw TaskError(std::format("\"{}\" is not working or review", change.state));
    Transaction transaction(*this);
    const Task before = require(id);
    if (before.bot != bot || before.state == "open")
        throw TaskError(std::format("{} does not have {}: claim it first", bot, before.name()));
    if (!before.active())
        throw TaskError(std::format("{} is {}", before.name(), before.state));
    Task after = before;
    if (!change.state.empty())
        after.state = change.state;
    if (change.progress)
        after.progress = *change.progress;
    if (change.directory)
        after.directory = *change.directory;
    for (const auto& pr : change.prs)
        if (std::find(after.prs.begin(), after.prs.end(), pr) == after.prs.end())
            after.prs.push_back(pr);
    if (after.state == before.state && after.progress == before.progress && after.directory == before.directory
        && after.prs == before.prs)
        return before; // a repeat
    Statement(*this,
              "UPDATE tasks SET state = ?, progress = ?, directory = ?, prs = ?, updated = ? "
              "WHERE id = ? AND bot = ? AND state IN ('claimed', 'working', 'review')")
        .bind(after.state)
        .bind(after.progress)
        .bind(after.directory)
        .bind(Json(after.prs).dump())
        .bind(now())
        .bind(id)
        .bind(bot)
        .run();
    if (after.state != before.state)
        log(id, bot, "state", after.state);
    transaction.commit();
    return require(id);
}

Task TaskList::finish(std::int64_t id, const std::string& bot, const std::string& result, const std::string& reason)
{
    if (result != "done" && result != "failed")
        throw TaskError(std::format("\"{}\" is not done or failed", result));
    Transaction transaction(*this);
    const Task before = require(id);
    if (before.bot != bot || before.state == "open")
        throw TaskError(std::format("{} does not have {}: claim it first", bot, before.name()));
    if (before.state == result)
        return before; // a repeat
    if (!before.active())
        throw TaskError(std::format("{} is {} already", before.name(), before.state));
    Statement(*this,
              // A task that is done still waits for the owner when the verifier said so: its report is checked.
              "UPDATE tasks SET state = ?1, reason = ?2, finished = ?3, updated = ?3, needs_owner = (?1 = 'done' AND "
              "verify = 1 AND not_met_streak >= ?6) WHERE id = ?4 AND bot = ?5 AND state IN ('claimed', 'working', "
              "'review')")
        .bind(result)
        .bind(reason)
        .bind(now())
        .bind(id)
        .bind(bot)
        .bind(std::int64_t(NotMetAsk))
        .run();
    closeWaitNotices(id);
    log(id, bot, result, "");
    transaction.commit();
    return require(id);
}

Task TaskList::handOff(std::int64_t id, const std::string& bot, const std::string& directory, const std::string& size)
{
    if (bot.empty())
        throw TaskError("a hand-off needs a bot");
    Transaction transaction(*this);
    const Task before = require(id);
    if (before.state == "open" && before.bot == bot && before.directory == directory)
        return before;
    if (before.state != "open")
        throw TaskError(std::format("{} is {}", before.name(), before.state));
    if (!before.bot.empty())
        throw TaskError(std::format("{} is for {}", before.name(), before.bot));
    if (before.size != size)
        throw TaskError(std::format("{} is {} now", before.name(), before.size.empty() ? "of no size" : before.size));
    // The bot took or got another task since the router looked.
    Statement other(*this, "SELECT id FROM tasks WHERE bot = ? AND id <> ? AND state NOT IN ('done', 'failed')");
    other.bind(bot).bind(id);
    if (other.step())
        throw TaskError(std::format("{} has T-{}", bot, other.number(0)));
    Statement(*this,
              "UPDATE tasks SET bot = ?, dispatch_assigned = 0, directory = ?, reason = '', updated = ? WHERE id = ? "
              "AND state = 'open' AND bot = ''")
        .bind(bot)
        .bind(directory)
        .bind(now())
        .bind(id)
        .run();
    closeWaitNotices(id);
    log(id, bot, "handed", directory);
    transaction.commit();
    return require(id);
}

bool TaskList::takeBack(std::int64_t id, const std::string& bot, const std::string& reason)
{
    Transaction transaction(*this);
    const int changed =
        Statement(*this,
                  "UPDATE tasks SET bot = '', dispatch_assigned = 0, reason = ?, spawn_state = '', worker_pane = 0, "
                  "worker_session = '', spawn_attempts = 0, updated = ? WHERE id = ? AND "
                  "state = 'open' AND bot = ? AND bot <> ''")
            .bind(reason)
            .bind(now())
            .bind(id)
            .bind(bot)
            .run();
    if (changed == 1)
        log(id, bot, "taken back", reason);
    transaction.commit();
    return changed == 1;
}

void TaskList::closeWaitNotices(std::int64_t id)
{
    Statement(*this, "UPDATE notices SET closed = 1 WHERE task = ? AND key <> '' AND closed = 0").bind(id).run();
}

void TaskList::setReason(std::int64_t id, const std::string& reason)
{
    Transaction transaction(*this);
    Statement(*this, "UPDATE tasks SET reason = ?, updated = ? WHERE id = ? AND state = 'open' AND reason <> ?")
        .bind(reason)
        .bind(now())
        .bind(id)
        .bind(reason)
        .run();
    transaction.commit();
}

Task TaskList::route(std::int64_t id, const std::string& size)
{
    if (size != "big" && size != "small")
        throw TaskError(std::format("\"{}\" is not big or small", size));
    Transaction transaction(*this);
    const Task before = require(id);
    if (!before.active())
        throw TaskError(std::format("{} is {}", before.name(), before.state));
    if (before.size == size && before.routeStep == "owner")
        return before;
    Statement(*this,
              "UPDATE tasks SET size = ?, route_step = 'owner', route_probability = NULL, "
              "bot = CASE WHEN state = 'open' THEN '' ELSE bot END, "
              "dispatch_assigned = CASE WHEN state = 'open' THEN 0 ELSE dispatch_assigned END, "
              "spawn_state = CASE WHEN state = 'open' THEN '' ELSE spawn_state END, "
              "worker_pane = CASE WHEN state = 'open' THEN 0 ELSE worker_pane END, "
              "worker_session = CASE WHEN state = 'open' THEN '' ELSE worker_session END, "
              "spawn_attempts = CASE WHEN state = 'open' THEN 0 ELSE spawn_attempts END, "
              "updated = ? WHERE id = ?")
        .bind(size)
        .bind(now())
        .bind(id)
        .run();
    log(id, "", "routed", size);
    transaction.commit();
    return require(id);
}

Task TaskList::give(std::int64_t id, const std::string& bot)
{
    if (bot.empty())
        throw TaskError("give needs a bot");
    Transaction transaction(*this);
    const Task before = require(id);
    if (!before.active())
        throw TaskError(std::format("{} is {}", before.name(), before.state));
    // A repeat changes nothing. An open task that the router or dispatcher handed to this bot is not yet the
    // owner's choice: the give is written, so that the router or dispatcher does not take the task back.
    if (before.bot == bot && (before.state != "open" || (before.routeStep == "owner" && !before.dispatchAssigned)))
        return before;
    Statement(*this,
              // The verdicts were of the work of the bot before: the new bot starts with none, and its report
              // gets a run of its own.
              "UPDATE tasks SET state = 'open', bot = ?1, dispatch_assigned = 0, account = '', reason = '', "
              "route_step = 'owner', route_probability = NULL, claimed = 0, updated = ?2, not_met_streak = 0, "
              "verify_run = '', verify_state = '', verify_reason = '', verify_bot = '', verify_at = 0, "
              "verify_told = 1, verify_report = 0, spawn_state = '', worker_pane = 0, worker_session = '', "
              "spawn_attempts = 0, needs_owner = EXISTS (SELECT 1 FROM questions WHERE task = ?3 AND answer IS NULL) "
              "WHERE id = ?3")
        .bind(bot)
        .bind(now())
        .bind(id)
        .run();
    Statement(*this, "UPDATE goals SET verdict = '', note = '' WHERE task = ?").bind(id).run();
    closeWaitNotices(id);
    log(id, bot, "given", before.bot);
    transaction.commit();
    return require(id);
}

Task TaskList::cancel(std::int64_t id)
{
    Transaction transaction(*this);
    const Task before = require(id);
    if (!before.active())
        return before;
    Statement(*this,
              "UPDATE tasks SET state = 'failed', reason = 'canceled', finished = ?, updated = ?, needs_owner = 0 "
              "WHERE id = ?")
        .bind(now())
        .bind(now())
        .bind(id)
        .run();
    closeWaitNotices(id);
    log(id, before.bot, "canceled", "");
    transaction.commit();
    return require(id);
}

Question TaskList::ask(std::int64_t id, const std::string& bot, const std::string& question,
                       const std::vector<std::string>& options)
{
    if (question.empty())
        throw TaskError("a question needs its text");
    Transaction transaction(*this);
    const Task task = require(id);
    if (task.bot != bot || !task.active() || task.state == "open")
        throw TaskError(std::format("{} does not have {}", bot, task.name()));
    // The same open question again is a repeat.
    for (const auto& open : questions(id))
        if (!open.answer && open.question == question)
            return open;
    Statement(*this, "INSERT INTO questions (task, bot, question, options, asked) VALUES (?, ?, ?, ?, ?)")
        .bind(id)
        .bind(bot)
        .bind(question)
        .bind(Json(options).dump())
        .bind(now())
        .run();
    Statement(*this, "UPDATE tasks SET needs_owner = 1, updated = ? WHERE id = ?").bind(now()).bind(id).run();
    log(id, bot, "asked", "");
    transaction.commit();
    return questions(id).back();
}

AnswerOutcome TaskList::answerQuestion(std::int64_t id, const std::string& text, std::int64_t question)
{
    return answerIn(id, text, question, false);
}

AnswerOutcome TaskList::answerIn(std::int64_t id, const std::string& text, std::int64_t question, bool oldest)
{
    Transaction transaction(*this);
    const Task task = require(id);
    const auto all = questions(id);
    std::optional<Question> target;
    if (question != 0) {
        for (const auto& one : all)
            if (one.id == question)
                target = one;
        if (!target)
            throw TaskError(std::format("{} has no question {}", task.name(), question));
    } else {
        std::vector<Question> open;
        for (const auto& one : all)
            if (!one.answer)
                open.push_back(one);
        // With two open questions, a repeat of the answer to the first would answer the second: the caller
        // names the question.
        if (open.size() > 1 && task.active() && !oldest) {
            std::string numbers;
            for (const auto& one : open)
                numbers += (numbers.empty() ? "" : ", ") + std::to_string(one.id);
            throw TaskError(std::format("{} has {} open questions ({}): name one with --question N", task.name(),
                                        open.size(), numbers));
        }
        if (!open.empty())
            target = open.front();
        // No open question: the answer can be a repeat of the last one.
        else if (!all.empty() && all.back().answer == text)
            target = all.back();
    }
    if (target && target->answer) {
        if (*target->answer == text)
            return {"repeat", std::format("{} has this answer already: nothing changed", task.name()), target};
        return {"gone", std::format("the question of {} has another answer already: nothing changed", task.name()),
                std::nullopt};
    }
    if (!target)
        return {"gone", std::format("{} has no open question: nothing changed", task.name()), std::nullopt};
    if (!task.active())
        return {"gone", std::format("{} is {}: nothing changed", task.name(), task.state), std::nullopt};
    Statement(*this, "UPDATE questions SET answer = ?, answered = ? WHERE id = ? AND answer IS NULL")
        .bind(text)
        .bind(now())
        .bind(target->id)
        .run();
    // The task waits for the owner while a question is open, or while the verifier said so.
    Statement(*this,
              "UPDATE tasks SET needs_owner = (not_met_streak >= ?3) OR EXISTS "
              "(SELECT 1 FROM questions WHERE task = ?1 AND answer IS NULL), updated = ?2 WHERE id = ?1")
        .bind(id)
        .bind(now())
        .bind(std::int64_t(NotMetAsk))
        .run();
    log(id, "", "answered", "");
    transaction.commit();
    for (const auto& one : questions(id))
        if (one.id == target->id)
            return {"answered", {}, one};
    return {"answered", {}, target};
}

Question TaskList::answer(std::int64_t id, const std::string& text)
{
    // The oldest open question, found in the transaction of the answer.
    const AnswerOutcome outcome = answerIn(id, text, 0, true);
    if (outcome.result != "answered" || !outcome.question)
        throw TaskError(std::format("T-{} has no open question", id));
    return *outcome.question;
}

std::vector<Question> TaskList::questions(std::int64_t id)
{
    Statement read(*this, std::format("SELECT {} FROM questions WHERE task = ? ORDER BY id", QuestionColumns));
    read.bind(id);
    std::vector<Question> out;
    while (read.step())
        out.push_back(readQuestion(read));
    return out;
}

std::vector<Question> TaskList::openQuestions()
{
    Statement read(*this,
                   std::format("SELECT {} FROM questions WHERE answer IS NULL AND task IN "
                               "(SELECT id FROM tasks WHERE state NOT IN ('done', 'failed')) ORDER BY id",
                               QuestionColumns));
    std::vector<Question> out;
    while (read.step())
        out.push_back(readQuestion(read));
    return out;
}

std::vector<Question> TaskList::pendingAnswers(const std::string& bot)
{
    if (bot.empty())
        return {};
    Statement read(*this,
                   // The bot that has the task now gets the answer. A task that is open again (the owner gave
                   // it to another bot) keeps the answer for the bot that claims it.
                   std::format("SELECT {} FROM questions WHERE answer IS NOT NULL AND delivered = 0 AND "
                               "(SELECT CASE WHEN tasks.state = 'open' THEN '' ELSE tasks.bot END FROM tasks "
                               "WHERE tasks.id = questions.task) = ? ORDER BY id",
                               QuestionColumns));
    read.bind(bot);
    std::vector<Question> out;
    while (read.step())
        out.push_back(readQuestion(read));
    return out;
}

void TaskList::markDelivered(std::int64_t question)
{
    Transaction transaction(*this);
    Statement(*this, "UPDATE questions SET delivered = 1 WHERE id = ? AND delivered = 0").bind(question).run();
    transaction.commit();
}

void TaskList::setGoals(std::int64_t id, const std::vector<std::string>& goals, std::optional<bool> verify)
{
    Transaction transaction(*this);
    const Task task = require(id);
    std::vector<std::string> before;
    for (const auto& goal : this->goals(id))
        before.push_back(goal.text);
    const bool newGoals = before != goals;
    const bool newVerify = verify && *verify != task.verify;
    if (!newGoals && !newVerify)
        return;
    if (newGoals) {
        Statement(*this, "DELETE FROM goals WHERE task = ?").bind(id).run();
        int position = 0;
        for (const auto& goal : goals)
            Statement(*this, "INSERT INTO goals (task, position, text) VALUES (?, ?, ?)")
                .bind(id)
                .bind(std::int64_t(++position))
                .bind(goal)
                .run();
        // New goals have no verdict: the next report, or the report that there is, gets a new run.
        Statement(*this,
                  "UPDATE tasks SET not_met_streak = 0, verify_run = '', verify_state = '', verify_reason = '', "
                  "verify_bot = '', verify_at = 0, verify_told = 1, verify_report = 0, needs_owner = EXISTS (SELECT 1 "
                  "FROM questions WHERE task = ?2 AND answer IS NULL), updated = ?1 WHERE id = ?2")
            .bind(now())
            .bind(id)
            .run();
        log(id, "", "goals", std::to_string(goals.size()));
    }
    if (newVerify)
        writeVerify(id, *verify);
    transaction.commit();
}

std::vector<Goal> TaskList::goals(std::int64_t id)
{
    Statement read(*this, "SELECT position, text, verdict, note FROM goals WHERE task = ? ORDER BY position");
    read.bind(id);
    std::vector<Goal> out;
    while (read.step())
        out.push_back({int(read.number(0)), read.text(1), read.text(2), read.text(3)});
    return out;
}

void TaskList::setReport(std::int64_t id, const std::string& bot, const std::string& text)
{
    Transaction transaction(*this);
    const Task task = require(id);
    if (task.bot != bot || task.state == "open")
        throw TaskError(std::format("{} does not have {}", bot, task.name()));
    if (const auto before = report(id); before && before->text == text)
        return;
    Statement(*this,
              // A new text is newer than the text before it, also in the same second: a verifier run that read
              // the old text does not count for the new one.
              "INSERT INTO reports (task, text, bot, updated) VALUES (?1, ?2, ?3, ?4) "
              "ON CONFLICT (task) DO UPDATE SET text = ?2, bot = ?3, updated = MAX(?4, updated + 1)")
        .bind(id)
        .bind(text)
        .bind(bot)
        .bind(now())
        .run();
    log(id, bot, "report", "");
    transaction.commit();
}

std::optional<Report> TaskList::report(std::int64_t id)
{
    Statement read(*this, "SELECT text, bot, updated FROM reports WHERE task = ?");
    read.bind(id);
    if (!read.step())
        return std::nullopt;
    return Report{read.text(0), read.text(1), read.number(2)};
}

Task TaskList::setVerdicts(std::int64_t id, const std::string& run, const std::vector<Goal>& verdicts,
                           const std::string& verifier, const RunBasis* basis)
{
    if (run.empty())
        throw TaskError("a verifier run needs its name");
    Transaction transaction(*this);
    require(id);
    {
        Statement last(*this, "SELECT verify_run FROM tasks WHERE id = ?");
        last.bind(id);
        if (last.step() && last.text(0) == run)
            return require(id); // a repeat of the same run
    }
    if (basis && !basisHolds(id, *basis))
        return require(id); // the run read other goals: its verdicts are of nothing that the task has
    bool notMet = false;
    for (const auto& verdict : verdicts) {
        if (verdict.verdict != "met" && verdict.verdict != "not met")
            throw TaskError(std::format("\"{}\" is not met or not met", verdict.verdict));
        notMet = notMet || verdict.verdict == "not met";
        if (Statement(*this, "UPDATE goals SET verdict = ?, note = ? WHERE task = ? AND position = ?")
                .bind(verdict.verdict)
                .bind(verdict.note)
                .bind(id)
                .bind(std::int64_t(verdict.position))
                .run()
            != 1)
            throw TaskError(std::format("T-{} has no goal {}", id, verdict.position));
    }
    Statement(*this,
              "UPDATE tasks SET not_met_streak = CASE WHEN ?1 THEN not_met_streak + 1 ELSE 0 END, "
              "verify_run = ?2, updated = ?3, verify_state = CASE WHEN ?1 THEN 'not met' ELSE 'met' END, "
              "verify_reason = '', verify_bot = ?5, verify_at = ?3, verify_told = 0, "
              "verify_report = MAX(verify_report, ?6) WHERE id = ?4")
        .bind(std::int64_t(notMet))
        .bind(run)
        .bind(now())
        .bind(id)
        .bind(verifier)
        .bind(basis ? basis->reportAt : std::int64_t(0))
        .run();
    Statement(*this,
              // A task that failed does not wait for the owner because of the verifier, as in finish().
              "UPDATE tasks SET needs_owner = (state <> 'failed' AND not_met_streak >= ?1) OR EXISTS "
              "(SELECT 1 FROM questions WHERE task = ?2 AND answer IS NULL) WHERE id = ?2")
        .bind(std::int64_t(NotMetAsk))
        .bind(id)
        .run();
    log(id, "", "verdicts", notMet ? "not met" : "met");
    transaction.commit();
    return require(id);
}

Task TaskList::failVerification(std::int64_t id, const std::string& run, const std::string& reason,
                                const std::string& verifier, const RunBasis* basis)
{
    if (run.empty())
        throw TaskError("a verifier run needs its name");
    Transaction transaction(*this);
    const Task before = require(id);
    if (before.verifyRun == run)
        return before; // a repeat of the same run
    if (basis && !basisHolds(id, *basis))
        return before;
    Statement(*this,
              "UPDATE tasks SET verify_run = ?, verify_state = 'failed', verify_reason = ?, verify_bot = ?, "
              "verify_at = ?, verify_told = 0, updated = ?, verify_report = MAX(verify_report, ?) WHERE id = ?")
        .bind(run)
        .bind(reason)
        .bind(verifier)
        .bind(now())
        .bind(now())
        .bind(basis ? basis->reportAt : std::int64_t(0))
        .bind(id)
        .run();
    log(id, "", "verdicts", "failed");
    transaction.commit();
    return require(id);
}

bool TaskList::basisHolds(std::int64_t id, const RunBasis& basis)
{
    const Task task = require(id);
    if (!task.verify)
        return false;
    std::vector<std::string> texts;
    for (const auto& goal : goals(id))
        texts.push_back(goal.text);
    return texts == basis.goals;
}

void TaskList::writeVerify(std::int64_t id, bool verify)
{
    // A task that leaves the verifier does not wait for the owner because of it.
    Statement(*this,
              "UPDATE tasks SET verify = ?1, updated = ?2, not_met_streak = CASE WHEN ?1 THEN not_met_streak ELSE 0 "
              "END, needs_owner = (?1 AND not_met_streak >= ?4) OR EXISTS (SELECT 1 FROM questions WHERE task = ?3 "
              "AND answer IS NULL) WHERE id = ?3")
        .bind(std::int64_t(verify))
        .bind(now())
        .bind(id)
        .bind(std::int64_t(NotMetAsk))
        .run();
    log(id, "", "verify", verify ? "on" : "off");
}

Task TaskList::setVerify(std::int64_t id, bool verify)
{
    Transaction transaction(*this);
    const Task before = require(id);
    if (before.verify == verify)
        return before;
    writeVerify(id, verify);
    transaction.commit();
    return require(id);
}

std::string TaskList::runOf(const Report& report)
{
    return std::format("report-{}", report.updated);
}

std::vector<Task> TaskList::verifyDue(const std::string& bot)
{
    std::vector<Task> out;
    if (bot.empty())
        return out;
    Statement read(*this,
                   std::format("SELECT {} FROM tasks WHERE bot = ? AND verify = 1 AND state NOT IN ('open', 'failed') "
                               "AND EXISTS (SELECT 1 FROM goals WHERE goals.task = tasks.id) AND EXISTS (SELECT 1 "
                               "FROM reports WHERE reports.task = tasks.id AND reports.updated > tasks.verify_report) "
                               "ORDER BY id",
                               TaskColumns));
    read.bind(bot);
    while (read.step())
        out.push_back(readTask(read));
    return out;
}

std::vector<Task> TaskList::notMetTasks()
{
    Statement read(*this,
                   std::format("SELECT {} FROM tasks WHERE verify = 1 AND not_met_streak >= ? AND "
                               "state <> 'failed' ORDER BY id",
                               TaskColumns));
    read.bind(std::int64_t(NotMetAsk));
    std::vector<Task> out;
    while (read.step())
        out.push_back(readTask(read));
    return out;
}

std::vector<Task> TaskList::pendingVerdicts(const std::string& bot)
{
    std::vector<Task> out;
    if (bot.empty())
        return out;
    Statement read(*this,
                   std::format("SELECT {} FROM tasks WHERE bot = ? AND state <> 'open' AND verify_told = 0 AND "
                               "verify_state <> '' ORDER BY id",
                               TaskColumns));
    read.bind(bot);
    while (read.step())
        out.push_back(readTask(read));
    return out;
}

void TaskList::markVerdictTold(std::int64_t id, const std::string& run)
{
    Transaction transaction(*this);
    Statement(*this, "UPDATE tasks SET verify_told = 1 WHERE id = ? AND verify_run = ? AND verify_told = 0")
        .bind(id)
        .bind(run)
        .run();
    transaction.commit();
}

void TaskList::registerBot(const BotRow& bot)
{
    Transaction transaction(*this);
    Statement(
        *this,
        "INSERT INTO bots (bot, account, agent, roles, models, state_dir, seen, config_dir) VALUES (?1, ?2, ?3, ?4, "
        "?5, ?6, ?7, ?8) ON CONFLICT (bot) DO UPDATE SET account = ?2, agent = ?3, roles = ?4, models = ?5, "
        "state_dir = ?6, seen = ?7, config_dir = ?8")
        .bind(bot.bot)
        .bind(bot.account)
        .bind(bot.agent)
        .bind(bot.roles)
        .bind(bot.models)
        .bind(bot.stateDir)
        .bind(now())
        .bind(bot.configDir)
        .run();
    transaction.commit();
}

std::vector<BotRow> TaskList::bots()
{
    Statement read(*this,
                   "SELECT bot, account, agent, roles, models, state_dir, cooldown_until, cooldown_reason, seen, "
                   "config_dir FROM bots ORDER BY bot");
    std::vector<BotRow> out;
    while (read.step())
        out.push_back({read.text(0), read.text(1), read.text(2), read.text(3), read.text(4), read.text(5),
                       read.number(6), read.text(7), read.number(8), read.text(9)});
    return out;
}

std::optional<BotRow> TaskList::bot(const std::string& id)
{
    for (auto& row : bots())
        if (row.bot == id)
            return row;
    return std::nullopt;
}

void TaskList::setCooldown(const std::string& bot, std::int64_t until, const std::string& reason)
{
    Transaction transaction(*this);
    Statement(*this, "INSERT INTO bots (bot) VALUES (?) ON CONFLICT (bot) DO NOTHING").bind(bot).run();
    const int changed = Statement(*this,
                                  "UPDATE bots SET cooldown_until = ?1, cooldown_reason = ?2 WHERE bot = ?3 AND "
                                  "(cooldown_until <> ?1 OR cooldown_reason <> ?2)")
                            .bind(until)
                            .bind(reason)
                            .bind(bot)
                            .run();
    // endCooldown reads the start of a cooldown from its last event, so each start is an event.
    if (until || changed == 1)
        log(0, bot, until ? "cooldown" : "cooldown ended", reason);
    if (changed == 1) {
        const std::string key = "cooldown:" + bot;
        Statement(*this, "UPDATE notices SET closed = 1 WHERE key = ? AND closed = 0").bind(key).run();
        if (until)
            Statement(*this, "INSERT INTO notices (kind, text, bot, key, created) VALUES ('cooldown', ?, ?, ?, ?)")
                .bind(reason)
                .bind(bot)
                .bind(key)
                .bind(now())
                .run();
    }
    transaction.commit();
}

bool TaskList::endCooldown(const std::string& bot, std::int64_t evidence, const std::string& why)
{
    const auto ends = [&] {
        Statement read(*this,
                       "SELECT 1 FROM bots WHERE bot = ?1 AND cooldown_until > ?2 AND ?3 >= COALESCE((SELECT MAX(at) "
                       "FROM events WHERE task = 0 AND bot = ?1 AND kind = 'cooldown'), 0)");
        read.bind(bot).bind(now()).bind(evidence - CooldownSettle);
        return read.step();
    };
    // Each tool call asks this: only a cooldown that ends takes the write lock.
    if (!ends())
        return false;
    Transaction transaction(*this);
    if (!ends())
        return false; // another error came between
    Statement(*this, "UPDATE bots SET cooldown_until = 0, cooldown_reason = '' WHERE bot = ?").bind(bot).run();
    Statement(*this, "UPDATE notices SET closed = 1 WHERE key = ? AND closed = 0").bind("cooldown:" + bot).run();
    log(0, bot, "cooldown ended", why);
    transaction.commit();
    return true;
}

SystemRow TaskList::registerSystem(const SystemRow& input)
{
    if (!validSystemName(input.name))
        throw TaskError(
            std::format("system name \"{}\" must be 1 to 64 lowercase letters, digits, '.', '_' or '-', starting with "
                        "a letter or digit",
                        input.name));
    if (!validSystemHost(input.host))
        throw TaskError(
            std::format("system host \"{}\" must be 1 to 253 visible ASCII characters with no spaces", input.host));
    if (!validSystemKind(input.kind))
        throw TaskError(std::format("\"{}\" is not desktop, laptop, server, gpu-builder, arm64 or other", input.kind));
    const std::string status = input.status.empty() ? std::string("online") : input.status;
    if (!validSystemStatus(status))
        throw TaskError(std::format("\"{}\" is not online, offline or busy", status));
    if (input.slots < 1 || input.slots > 64)
        throw TaskError("system slots must be from 1 to 64");

    SystemRow row;
    row.name = input.name;
    row.host = input.host;
    row.kind = input.kind;
    row.arch = cleanSystemField(input.arch, MaxSystemArchBytes);
    row.gpu = cleanSystemField(input.gpu, MaxSystemGpuBytes);
    row.slots = input.slots;
    row.tags = cleanSystemTags(input.tags);
    row.status = status;
    row.notes = cleanSystemField(input.notes, MaxSystemNotesBytes);

    Transaction transaction(*this);
    if (const auto existing = system(row.name); existing && existing->host == row.host && existing->kind == row.kind
        && existing->arch == row.arch && existing->gpu == row.gpu && existing->slots == row.slots
        && existing->tags == row.tags && existing->status == row.status && existing->notes == row.notes)
        return *existing;
    const std::int64_t stamp = now();
    Statement(*this,
              "INSERT INTO systems (name, host, kind, arch, gpu, slots, tags, status, notes, updated_at) "
              "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10) "
              "ON CONFLICT (name) DO UPDATE SET host = ?2, kind = ?3, arch = ?4, gpu = ?5, slots = ?6, "
              "tags = ?7, status = ?8, notes = ?9, updated_at = ?10")
        .bind(row.name)
        .bind(row.host)
        .bind(row.kind)
        .bind(row.arch)
        .bind(row.gpu)
        .bind(std::int64_t(row.slots))
        .bind(Json(row.tags).dump())
        .bind(row.status)
        .bind(row.notes)
        .bind(stamp)
        .run();
    log(0, "", "system", row.name + ":" + row.kind);
    transaction.commit();
    row.updatedAt = stamp;
    return row;
}

SystemRow TaskList::setSystemStatus(const std::string& name, const std::string& status,
                                    const std::optional<std::string>& notes)
{
    if (!validSystemName(name))
        throw TaskError(std::format("system name \"{}\" is not valid", name));
    if (!validSystemStatus(status))
        throw TaskError(std::format("\"{}\" is not online, offline or busy", status));
    Transaction transaction(*this);
    const auto existing = system(name);
    if (!existing)
        throw TaskError(std::format("system \"{}\" is not registered", name));
    const std::string nextNotes = notes ? cleanSystemField(*notes, MaxSystemNotesBytes) : existing->notes;
    if (existing->status == status && existing->notes == nextNotes)
        return *existing;
    const std::int64_t stamp = now();
    Statement(*this, "UPDATE systems SET status = ?1, notes = ?2, updated_at = ?3 WHERE name = ?4")
        .bind(status)
        .bind(nextNotes)
        .bind(stamp)
        .bind(name)
        .run();
    log(0, "", "system_status", name + ":" + status);
    transaction.commit();
    SystemRow updated = *existing;
    updated.status = status;
    updated.notes = nextNotes;
    updated.updatedAt = stamp;
    return updated;
}

bool TaskList::removeSystem(const std::string& name)
{
    if (!validSystemName(name))
        throw TaskError(std::format("system name \"{}\" is not valid", name));
    Transaction transaction(*this);
    const int changed = Statement(*this, "DELETE FROM systems WHERE name = ?").bind(name).run();
    if (changed == 1)
        log(0, "", "system_removed", name);
    transaction.commit();
    return changed == 1;
}

std::optional<SystemRow> TaskList::system(const std::string& name)
{
    Statement read(*this, std::format("SELECT {} FROM systems WHERE name = ?", SystemColumns));
    read.bind(name);
    if (!read.step())
        return std::nullopt;
    return readSystem(read);
}

std::vector<SystemRow> TaskList::systems(const std::string& kindFilter)
{
    if (!kindFilter.empty() && !validSystemKind(kindFilter))
        throw TaskError(std::format("\"{}\" is not desktop, laptop, server, gpu-builder, arm64 or other", kindFilter));
    const std::string sql = kindFilter.empty()
        ? std::format("SELECT {} FROM systems ORDER BY name", SystemColumns)
        : std::format("SELECT {} FROM systems WHERE kind = ? ORDER BY name", SystemColumns);
    Statement read(*this, sql);
    if (!kindFilter.empty())
        read.bind(kindFilter);
    std::vector<SystemRow> out;
    while (read.step())
        out.push_back(readSystem(read));
    return out;
}

void TaskList::notice(const std::string& kind, const std::string& text, std::int64_t task, const std::string& bot,
                      const std::string& key)
{
    Transaction transaction(*this);
    if (!key.empty()) {
        Statement open(*this, "SELECT 1 FROM notices WHERE key = ? AND closed = 0");
        open.bind(key);
        if (open.step())
            return;
    }
    Statement(*this, "INSERT INTO notices (kind, text, task, bot, key, created) VALUES (?, ?, ?, ?, ?, ?)")
        .bind(kind)
        .bind(text)
        .bind(task)
        .bind(bot)
        .bind(key)
        .bind(now())
        .run();
    transaction.commit();
}

std::vector<Notice> TaskList::notices(int limit)
{
    // The notice of a cooldown says nothing after the cooldown ended, also when no command ended it.
    Statement read(*this,
                   "SELECT id, kind, text, task, bot, created, key FROM notices WHERE closed = 0 AND NOT "
                   "(kind = 'cooldown' AND COALESCE((SELECT cooldown_until FROM bots WHERE bots.bot = "
                   "notices.bot), 0) <= ?) ORDER BY id DESC LIMIT ?");
    read.bind(now()).bind(std::int64_t(limit));
    std::vector<Notice> out;
    while (read.step())
        out.push_back(
            {read.number(0), read.text(1), read.text(2), read.number(3), read.text(4), read.number(5), read.text(6)});
    return out;
}

void TaskList::closeNotice(const std::string& key)
{
    Transaction transaction(*this);
    Statement(*this, "UPDATE notices SET closed = 1 WHERE key = ? AND closed = 0").bind(key).run();
    transaction.commit();
}

int TaskList::closeNotices(const std::string& kind, const std::vector<std::string>& keep)
{
    Transaction transaction(*this);
    std::vector<std::int64_t> gone;
    {
        Statement read(*this, "SELECT id, key FROM notices WHERE kind = ? AND closed = 0");
        read.bind(kind);
        while (read.step())
            if (std::find(keep.begin(), keep.end(), read.text(1)) == keep.end())
                gone.push_back(read.number(0));
    }
    for (const std::int64_t id : gone)
        Statement(*this, "UPDATE notices SET closed = 1 WHERE id = ?").bind(id).run();
    transaction.commit();
    return int(gone.size());
}

bool TaskList::recordAsk(const std::string& bot, const std::string& session, const std::string& directory,
                         const std::string& command, const std::string& reason, const std::string& call,
                         const std::string& agent)
{
    if (reason.empty())
        throw TaskError("a record of the ask hook needs the reason");
    Transaction transaction(*this);
    {
        Statement same(*this,
                       "SELECT 1 FROM asks WHERE closed = 0 AND bot = ? AND session = ? AND call = ? AND "
                       "agent = ? AND command = ? AND reason = ? AND created >= ?");
        same.bind(bot).bind(session).bind(call).bind(agent).bind(command).bind(reason).bind(now() - AskMaxAge);
        if (same.step())
            return false; // a repeat
    }
    // A call with no id cannot be told from the one before it: its agent waits at this one now.
    if (call.empty())
        Statement(*this, "UPDATE asks SET closed = 1 WHERE closed = 0 AND bot = ? AND session = ? AND agent = ?")
            .bind(bot)
            .bind(session)
            .bind(agent)
            .run();
    Statement(*this,
              "INSERT INTO asks (bot, session, directory, command, reason, call, agent, created) VALUES (?, ?, "
              "?, ?, ?, ?, ?, ?)")
        .bind(bot)
        .bind(session)
        .bind(directory)
        .bind(command)
        .bind(reason)
        .bind(call)
        .bind(agent)
        .bind(now())
        .run();
    // The old records only fill the file.
    Statement(*this, "DELETE FROM asks WHERE created < ?").bind(now() - 7 * AskMaxAge).run();
    log(0, bot, "asks", reason);
    transaction.commit();
    return true;
}

int TaskList::settleAsks(const std::string& session, const std::string& call)
{
    Transaction transaction(*this);
    const int changed =
        Statement(*this, "UPDATE asks SET closed = 1 WHERE closed = 0 AND session = ?1 AND (?2 = '' OR call = ?2)")
            .bind(session)
            .bind(call)
            .run();
    transaction.commit();
    return changed;
}

int TaskList::settleAgentAsks(const std::string& session, const std::string& agent)
{
    Transaction transaction(*this);
    const int changed = Statement(*this, "UPDATE asks SET closed = 1 WHERE closed = 0 AND session = ? AND agent = ?")
                            .bind(session)
                            .bind(agent)
                            .run();
    transaction.commit();
    return changed;
}

std::vector<AskRecord> TaskList::asks()
{
    Statement read(
        *this,
        "SELECT id, bot, session, directory, command, reason, created, call, agent FROM asks WHERE closed = 0 "
        "AND created >= ? ORDER BY id");
    read.bind(now() - AskMaxAge);
    std::vector<AskRecord> out;
    while (read.step())
        out.push_back({read.number(0), read.text(1), read.text(2), read.text(3), read.text(4), read.text(5),
                       read.number(6), read.text(7), read.text(8)});
    return out;
}

std::string TaskList::setting(const std::string& key)
{
    for (const auto& known : listSettings()) {
        if (known.key != key)
            continue;
        Statement read(*this, "SELECT value FROM settings WHERE key = ?");
        read.bind(key);
        return read.step() ? read.text(0) : known.fallback;
    }
    throw TaskError(std::format("\"{}\" is no setting of the task list", key));
}

namespace {

/// @p value as the percentage of usage-stop: a whole number from 0 to 100.
std::optional<int> usageStopOf(const std::string& value)
{
    int number = -1;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc() || end != value.data() + value.size() || number < 0 || number > 100)
        return std::nullopt;
    return number;
}

/// @p value as max-workers: a whole number from 1 to 8.
std::optional<int> maxWorkersOf(const std::string& value)
{
    int number = -1;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc() || end != value.data() + value.size() || number < 1 || number > 8)
        return std::nullopt;
    return number;
}

bool validSpawnState(const std::string& state)
{
    return state.empty() || state == "pending" || state == "spawning" || state == "running" || state == "blocked_quota"
        || state == "blocked_slots" || state == "failed" || state == "exited";
}

} // namespace

bool TaskList::leaseForDispatch(std::int64_t id, const std::string& bot, const std::string& umbrella,
                                const std::string& directory, std::int64_t leaseSeconds, int maxWorkersCap)
{
    if (bot.empty())
        throw TaskError("a dispatch lease needs a bot");
    const int cap = maxWorkersCap > 0 ? maxWorkersCap : maxWorkers();
    Transaction transaction(*this);
    const std::int64_t stamp = now();
    const std::int64_t staleBefore = stamp - std::max<std::int64_t>(1, leaseSeconds);
    // Enforce max-workers atomically inside the BEGIN IMMEDIATE transaction.
    std::int64_t runningNow = 0;
    {
        Statement countStmt(*this,
                            "SELECT COUNT(*) FROM tasks WHERE state IN ('open', 'claimed', 'working', 'review') AND "
                            "(spawn_state = 'running' OR (spawn_state = 'spawning' AND updated > ?1) OR "
                            "(worker_pane > 0 AND spawn_state NOT IN ('failed', 'exited')))");
        countStmt.bind(staleBefore);
        runningNow = countStmt.step() ? countStmt.number(0) : 0;
    }
    if (runningNow >= cap) {
        transaction.commit();
        return false;
    }
    const int changed =
        Statement(
            *this,
            "UPDATE tasks SET bot = ?1, dispatch_assigned = CASE WHEN bot = '' THEN 1 ELSE dispatch_assigned END, "
            "worker_pane = 0, worker_session = '', umbrella = CASE WHEN ?2 <> '' THEN ?2 ELSE umbrella END, "
            "directory = CASE WHEN ?3 <> '' THEN ?3 ELSE directory END, spawn_state = 'spawning', "
            "spawn_attempts = spawn_attempts + 1, reason = '', updated = ?4 "
            "WHERE id = ?5 AND state = 'open' AND "
            "(bot = '' OR bot = ?1 OR (spawn_state = 'spawning' AND updated <= ?6 AND dispatch_assigned = 1)) AND "
            "(spawn_state IN ('', 'pending', 'blocked_quota', 'blocked_slots') OR "
            "(spawn_state = 'spawning' AND updated <= ?6))")
            .bind(bot)
            .bind(umbrella)
            .bind(directory)
            .bind(stamp)
            .bind(id)
            .bind(staleBefore)
            .run();
    if (changed == 1)
        log(id, bot, "dispatch_lease", directory);
    transaction.commit();
    return changed == 1;
}

bool TaskList::releaseSpawnLease(std::int64_t id, const std::string& nextState, const std::string& reason,
                                 const std::string& expectedBot)
{
    if (!nextState.empty() && nextState != "pending" && nextState != "failed")
        throw TaskError(std::format("\"{}\" is not pending or failed", nextState));
    Transaction transaction(*this);
    const Task before = require(id);
    if (before.state != "open" || before.spawnState != "spawning")
        return false;
    if (!expectedBot.empty() && !before.bot.empty() && before.bot != expectedBot)
        return false;
    const bool clearBot = nextState != "failed" && before.dispatchAssigned;
    const std::string nextBot = clearBot ? std::string() : before.bot;
    const std::int64_t nextDispatchAssigned = clearBot ? 0 : std::int64_t(before.dispatchAssigned);
    const std::string nextReason = !reason.empty() ? reason : before.reason;
    const std::int64_t stamp = now();
    Statement(*this,
              "UPDATE tasks SET bot = ?1, dispatch_assigned = ?2, worker_pane = 0, worker_session = '', "
              "spawn_state = ?3, reason = ?4, updated = ?5 WHERE id = ?6 AND state = 'open' AND "
              "spawn_state = 'spawning'")
        .bind(nextBot)
        .bind(nextDispatchAssigned)
        .bind(nextState)
        .bind(nextReason)
        .bind(stamp)
        .bind(id)
        .run();
    const std::string detail = nextState.empty() ? nextReason
        : nextReason.empty()                     ? nextState
                                                 : nextState + ": " + nextReason;
    log(id, before.bot, "dispatch_release", detail);
    transaction.commit();
    return true;
}

int TaskList::expireStaleSpawningLeases(std::int64_t leaseSeconds)
{
    Transaction transaction(*this);
    const std::int64_t stamp = now();
    const std::int64_t staleBefore = stamp - std::max<std::int64_t>(1, leaseSeconds);
    std::vector<std::pair<std::int64_t, std::string>> expired;
    {
        Statement read(*this,
                       "SELECT id, bot FROM tasks WHERE state = 'open' AND spawn_state = 'spawning' AND "
                       "updated <= ?1 ORDER BY id");
        read.bind(staleBefore);
        while (read.step())
            expired.emplace_back(read.number(0), read.text(1));
    }
    if (expired.empty())
        return 0;
    for (const auto& [taskId, bot] : expired) {
        Statement(*this,
                  "UPDATE tasks SET spawn_state = 'pending', worker_pane = 0, worker_session = '', "
                  "bot = CASE WHEN dispatch_assigned = 1 THEN '' ELSE bot END, dispatch_assigned = 0, "
                  "reason = 'spawn lease expired', updated = ?1 WHERE id = ?2 AND state = 'open' AND "
                  "spawn_state = 'spawning'")
            .bind(stamp)
            .bind(taskId)
            .run();
        log(taskId, bot, "dispatch_expired", "spawn lease expired");
    }
    transaction.commit();
    return int(expired.size());
}

Task TaskList::recordWorker(std::int64_t id, std::int64_t pane, const std::string& session,
                            const std::string& spawnState, const std::string& reason)
{
    if (!validSpawnState(spawnState))
        throw TaskError(std::format("\"{}\" is not a valid worker state", spawnState));
    Transaction transaction(*this);
    const Task before = require(id);
    if (!before.active())
        throw TaskError(std::format("{} is {}", before.name(), before.state));
    const std::string nextState = spawnState.empty() ? before.spawnState : spawnState;
    const bool clearing = nextState == "exited" || nextState == "failed" || nextState == "pending";
    const std::int64_t nextPane = clearing ? 0 : (pane > 0 ? pane : before.workerPane);
    const std::string nextSession = clearing ? std::string() : (!session.empty() ? session : before.workerSession);
    const std::string nextReason = !reason.empty() ? reason : before.reason;
    const bool clearBot =
        before.state == "open" && before.spawnState == "spawning" && nextState == "pending" && before.dispatchAssigned;
    const std::string nextBot = clearBot ? std::string() : before.bot;
    const bool nextDispatchAssigned = clearBot ? false : before.dispatchAssigned;
    if (nextPane == before.workerPane && nextSession == before.workerSession && nextState == before.spawnState
        && nextReason == before.reason && nextBot == before.bot && nextDispatchAssigned == before.dispatchAssigned) {
        transaction.commit();
        return before;
    }
    Statement(*this,
              "UPDATE tasks SET bot = ?1, dispatch_assigned = ?2, worker_pane = ?3, worker_session = ?4, "
              "spawn_state = ?5, reason = ?6, updated = ?7 WHERE id = ?8")
        .bind(nextBot)
        .bind(std::int64_t(nextDispatchAssigned))
        .bind(nextPane)
        .bind(nextSession)
        .bind(nextState)
        .bind(nextReason)
        .bind(now())
        .bind(id)
        .run();
    log(id, before.bot, "worker", nextState.empty() ? std::to_string(nextPane) : nextState);
    transaction.commit();
    return require(id);
}

std::vector<Task> TaskList::markWorkerPaneExited(std::int64_t pane, const std::string& reason)
{
    if (pane <= 0)
        return {};
    Transaction transaction(*this);
    std::vector<Task> matched;
    {
        Statement read(*this,
                       std::format("SELECT {} FROM tasks WHERE state IN ('open', 'claimed', 'working', 'review') "
                                   "AND worker_pane = ?1 AND spawn_state NOT IN ('exited', 'failed') ORDER BY id",
                                   TaskColumns));
        read.bind(pane);
        while (read.step())
            matched.push_back(readTask(read));
    }
    if (matched.empty())
        return {};
    const std::int64_t stamp = now();
    std::vector<Task> out;
    out.reserve(matched.size());
    for (const auto& task : matched) {
        const std::string nextReason = !reason.empty() ? reason : task.reason;
        Statement(*this,
                  "UPDATE tasks SET worker_pane = 0, worker_session = '', spawn_state = 'exited', reason = ?1, "
                  "updated = ?2 WHERE id = ?3")
            .bind(nextReason)
            .bind(stamp)
            .bind(task.id)
            .run();
        log(task.id, task.bot, "worker", "exited");
        out.push_back(require(task.id));
    }
    transaction.commit();
    return out;
}

std::vector<Task> TaskList::reconcileWorkers(const LiveInventory& live, std::int64_t graceSeconds)
{
    if (!live.panesKnown && !live.sessionsKnown)
        return {};
    Transaction transaction(*this);
    const std::int64_t stamp = now();
    const std::int64_t cutoff = stamp - std::max<std::int64_t>(0, graceSeconds);
    std::vector<Task> candidates;
    {
        Statement read(*this,
                       std::format("SELECT {} FROM tasks WHERE state IN ('open', 'claimed', 'working', 'review') "
                                   "AND spawn_state NOT IN ('exited', 'failed') "
                                   "AND (worker_pane > 0 OR worker_session <> '') ORDER BY id",
                                   TaskColumns));
        while (read.step())
            candidates.push_back(readTask(read));
    }
    std::vector<Task> exited;
    for (const auto& task : candidates) {
        if (task.updated > cutoff)
            continue;
        const bool hasPane = task.workerPane > 0;
        const bool hasSession = !task.workerSession.empty();
        if (hasPane && live.panesKnown && live.panes.contains(task.workerPane))
            continue;
        if (hasSession && live.sessionsKnown && live.sessions.contains(task.workerSession))
            continue;
        const bool paneConfirmedGone = !hasPane || live.panesKnown;
        const bool sessionConfirmedGone = !hasSession || live.sessionsKnown;
        if (!paneConfirmedGone || !sessionConfirmedGone)
            continue;
        const std::string nextReason = task.reason.empty() ? std::string("worker exited") : task.reason;
        Statement(*this,
                  "UPDATE tasks SET worker_pane = 0, worker_session = '', spawn_state = 'exited', reason = ?1, "
                  "updated = ?2 WHERE id = ?3")
            .bind(nextReason)
            .bind(stamp)
            .bind(task.id)
            .run();
        log(task.id, task.bot, "worker", "exited");
        exited.push_back(require(task.id));
    }
    if (!exited.empty())
        transaction.commit();
    return exited;
}

void TaskList::markSpawnBlocked(std::int64_t id, const std::string& spawnState, const std::string& reason)
{
    if (!validSpawnState(spawnState))
        throw TaskError(std::format("\"{}\" is not a valid worker state", spawnState));
    Transaction transaction(*this);
    const std::int64_t stamp = now();
    const std::int64_t freshLeaseAfter = stamp - SpawnLeaseSeconds;
    Statement(*this,
              "UPDATE tasks SET spawn_state = ?1, reason = CASE WHEN ?2 <> '' THEN ?2 ELSE reason END, "
              "updated = ?3 WHERE id = ?4 AND state = 'open' AND spawn_state <> 'running' AND "
              "NOT (spawn_state = 'spawning' AND updated > ?5) AND "
              "(spawn_state <> ?1 OR (?2 <> '' AND reason <> ?2))")
        .bind(spawnState)
        .bind(reason)
        .bind(stamp)
        .bind(id)
        .bind(freshLeaseAfter)
        .run();
    transaction.commit();
}

int TaskList::usageStop()
{
    if (const auto stored = usageStopOf(setting("usage-stop")))
        return *stored;
    for (const auto& known : listSettings())
        if (known.key == "usage-stop")
            return usageStopOf(known.fallback).value_or(100);
    return 100;
}

bool TaskList::autoSpawn()
{
    return setting("auto-spawn") != "off";
}

int TaskList::maxWorkers()
{
    if (const auto stored = maxWorkersOf(setting("max-workers")))
        return *stored;
    for (const auto& known : listSettings())
        if (known.key == "max-workers")
            return maxWorkersOf(known.fallback).value_or(2);
    return 2;
}

void TaskList::setSetting(const std::string& key, const std::string& value)
{
    setting(key); // refuses a key it does not know
    if (key == "usage-stop") {
        if (!usageStopOf(value))
            throw TaskError("usage-stop is a whole number from 0 to 100");
    } else if ((key == "slot-ask" || key == "auto-spawn") && value != "on" && value != "off") {
        throw TaskError(std::format("{} is on or off", key));
    } else if (key == "max-workers") {
        if (!maxWorkersOf(value))
            throw TaskError("max-workers is a whole number from 1 to 8");
    }
    Transaction transaction(*this);
    const int changed = Statement(*this,
                                  "INSERT INTO settings (key, value) VALUES (?1, ?2) ON CONFLICT (key) DO UPDATE "
                                  "SET value = ?2 WHERE value <> ?2")
                            .bind(key)
                            .bind(value)
                            .run();
    if (changed == 1)
        log(0, "", "setting", key);
    transaction.commit();
}

std::vector<TaskEvent> TaskList::events(std::int64_t id, int limit)
{
    Statement read(*this, "SELECT at, task, bot, kind, detail FROM events WHERE task = ? ORDER BY id DESC LIMIT ?");
    read.bind(id).bind(std::int64_t(limit));
    std::vector<TaskEvent> out;
    while (read.step())
        out.push_back({read.number(0), read.number(1), read.text(2), read.text(3), read.text(4)});
    std::reverse(out.begin(), out.end());
    return out;
}

Json toJson(const Task& task)
{
    Json out = {{"id", task.name()},
                {"number", task.id},
                {"request", task.request},
                {"directory", task.directory},
                {"state", task.state},
                {"bot", task.bot},
                {"account", task.account},
                {"size", task.size},
                {"route_step", task.routeStep},
                {"source", task.source},
                {"origin", task.origin},
                {"prs", task.prs},
                {"progress", task.progress},
                {"reason", task.reason},
                {"verify", task.verify},
                {"not_met_streak", task.notMetStreak},
                {"needs_owner", task.needsOwner},
                {"created", task.created},
                {"updated", task.updated},
                {"claimed", task.claimed},
                {"finished", task.finished},
                {"verify_run", task.verifyRun},
                {"verify_state", task.verifyState},
                {"verify_reason", task.verifyReason},
                {"verify_bot", task.verifyBot},
                {"verify_at", task.verifyAt},
                {"umbrella", task.umbrella},
                {"spawn_state", task.spawnState},
                {"worker_pane", task.workerPane},
                {"worker_session", task.workerSession},
                {"spawn_attempts", task.spawnAttempts}};
    out["route_probability"] = task.routeProbability ? Json(*task.routeProbability) : Json(nullptr);
    return out;
}

Json toJson(const Question& question)
{
    return {{"id", question.id},           {"task", std::format("T-{}", question.task)},
            {"bot", question.bot},         {"question", question.question},
            {"options", question.options}, {"answer", question.answer ? Json(*question.answer) : Json(nullptr)},
            {"asked", question.asked},     {"answered", question.answered}};
}

Json toJson(const Goal& goal)
{
    return {{"position", goal.position}, {"text", goal.text}, {"verdict", goal.verdict}, {"note", goal.note}};
}

Json toJson(const Notice& notice)
{
    return {{"id", notice.id},     {"kind", notice.kind},
            {"text", notice.text}, {"task", notice.task ? Json(std::format("T-{}", notice.task)) : Json(nullptr)},
            {"bot", notice.bot},   {"created", notice.created},
            {"key", notice.key}};
}

Json toJson(const AskRecord& ask)
{
    return {{"id", ask.id},           {"bot", ask.bot},       {"session", ask.session}, {"directory", ask.directory},
            {"command", ask.command}, {"reason", ask.reason}, {"created", ask.created}, {"call", ask.call},
            {"agent", ask.agent}};
}

Json toJson(const BotRow& bot)
{
    return {{"bot", bot.bot},
            {"account", bot.account},
            {"agent", bot.agent},
            {"roles", bot.roles},
            {"models", bot.models},
            {"cooldown_until", bot.cooldownUntil},
            {"cooldown_reason", bot.cooldownReason},
            {"seen", bot.seen},
            {"config_dir", bot.configDir}};
}

Json toJson(const SystemRow& system)
{
    return {{"name", system.name},   {"host", system.host},        {"kind", system.kind}, {"arch", system.arch},
            {"gpu", system.gpu},     {"slots", system.slots},      {"tags", system.tags}, {"status", system.status},
            {"notes", system.notes}, {"updated", system.updatedAt}};
}

} // namespace Nocti
