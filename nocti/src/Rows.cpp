// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Rows.h"

#include "Files.h"
#include "Usage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <set>

namespace Nocti {

using Json = nlohmann::json;

namespace {

/// A character that a view must not get: a control character, a line or paragraph separator, or a
/// bidirectional control. The palette and the menus of Afterglow refuse a text with one.
bool hidden(char32_t c)
{
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x061C || c == 0x200E || c == 0x200F || c == 0x2028
        || c == 0x2029 || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
}

/// The character at @p at of @p text, which moves past it. A byte that starts no UTF-8 character is U+FFFD.
char32_t nextCharacter(const std::string& text, std::size_t& at)
{
    const auto byte = [&](std::size_t i) {
        return static_cast<unsigned char>(text[i]);
    };
    const unsigned char first = byte(at);
    int more = 0;
    char32_t c = 0;
    char32_t least = 0;
    if (first < 0x80) {
        ++at;
        return first;
    }
    if ((first & 0xE0) == 0xC0) {
        more = 1;
        c = first & 0x1F;
        least = 0x80;
    } else if ((first & 0xF0) == 0xE0) {
        more = 2;
        c = first & 0x0F;
        least = 0x800;
    } else if ((first & 0xF8) == 0xF0) {
        more = 3;
        c = first & 0x07;
        least = 0x10000;
    } else {
        ++at;
        return 0xFFFD;
    }
    if (at + std::size_t(more) >= text.size()) {
        ++at;
        return 0xFFFD;
    }
    for (int i = 1; i <= more; ++i) {
        if ((byte(at + std::size_t(i)) & 0xC0) != 0x80) {
            ++at;
            return 0xFFFD;
        }
        c = (c << 6) | (byte(at + std::size_t(i)) & 0x3F);
    }
    if (c < least || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
        ++at;
        return 0xFFFD;
    }
    at += std::size_t(more) + 1;
    return c;
}

void appendCharacter(std::string& out, char32_t c)
{
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    } else {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

const std::set<std::string>& rowStates()
{
    static const std::set<std::string> states = {"working", "blocked", "done", "error", "idle"};
    return states;
}

Json rowJson(const Row& row)
{
    Json out = Json::object();
    const std::string title = cleanText(row.title, RowLimits::Title);
    // Agent Fleet refuses the whole output for a row with no title.
    out["title"] = title.find_first_not_of(' ') == std::string::npos ? std::string("-") : title;
    if (rowStates().contains(row.state))
        out["state"] = row.state;
    if (row.meter)
        out["meter"] = std::clamp(*row.meter, 0, 100);
    Json lines = Json::array();
    for (const auto& line : row.lines) {
        if (lines.size() == RowLimits::Lines)
            break;
        if (const std::string clean = cleanText(line, RowLimits::Line); !clean.empty())
            lines.push_back(clean);
    }
    if (!lines.empty())
        out["lines"] = std::move(lines);
    // A link must name the variable as the pane has it: a value that a cut would change links nothing.
    if (!row.varName.empty() && !row.varValue.empty() && cleanText(row.varName, RowLimits::Var) == row.varName
        && cleanText(row.varValue, RowLimits::Var) == row.varValue)
        out["pane_var"] = {{"name", row.varName}, {"value", row.varValue}};
    Json actions = Json::array();
    for (const auto& action : row.actions) {
        if (actions.size() == RowLimits::Actions)
            break;
        const std::string name = cleanText(action.title, RowLimits::ActionTitle);
        const bool fits = !action.argv.empty() && action.argv.size() <= 64
            && std::all_of(action.argv.begin(), action.argv.end(), [](const std::string& argument) {
                   return argument.size() <= 4096;
               });
        // Agent Fleet refuses the whole output for an action with no title or no command.
        if (name.empty() || !fits)
            continue;
        actions.push_back({{"title", name}, {"argv", action.argv}});
    }
    if (!actions.empty())
        out["actions"] = std::move(actions);
    return out;
}

std::string dumped(const Json& value)
{
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

/// "62% (4m old)" for a window of the status JSON, or "unknown".
std::string windowLine(const Json& window)
{
    if (!window.is_object())
        return "unknown";
    const auto used = window.find("used");
    return std::format("{:.0f}% ({} old)", used != window.end() && used->is_number() ? used->get<double>() : 0.0,
                       spanText(fieldNumber(window, "age")));
}

/// The used percentage of a window of the status JSON, or nothing for a window that is unknown.
std::optional<int> windowUsed(const Json& window)
{
    if (!window.is_object())
        return std::nullopt;
    const auto used = window.find("used");
    if (used == window.end() || !used->is_number())
        return std::nullopt;
    const double value = used->get<double>();
    return std::isfinite(value) ? std::optional<int>(int(std::lround(std::clamp(value, 0.0, 100.0)))) : std::nullopt;
}

const Json& part(const Json& object, const char* key)
{
    static const Json none;
    if (!object.is_object())
        return none;
    const auto it = object.find(key);
    return it == object.end() ? none : *it;
}

/// The command of a slot or of a waiter on one line.
std::string commandLine(const Json& entry, std::size_t bytes)
{
    std::string out;
    if (const Json& command = part(entry, "command"); command.is_array())
        for (const auto& word : command)
            if (word.is_string())
                out += (out.empty() ? "" : " ") + word.get<std::string>();
    return cleanText(out, bytes);
}

/// "SET/REPO" for a worktree of a change set, else the last part of the path.
std::string shortDirectory(const std::string& directory)
{
    if (directory.empty())
        return {};
    const std::string marker = "/.worktrees/";
    if (const auto at = directory.rfind(marker); at != std::string::npos)
        return directory.substr(at + marker.size());
    const std::string name = std::filesystem::path(directory).filename().string();
    return name.empty() ? directory : name;
}

bool isRouter(const Json& bot)
{
    return fieldText(bot, "agent") == "router";
}

std::string usageLine(const Json& bot)
{
    const Json& usage = part(bot, "usage");
    return std::format("5h {} · 7d {}", windowLine(part(usage, "five_hour")), windowLine(part(usage, "seven_day")));
}

/// What the slots say of the holder @p name: "holds slot 1 for 12m", "waits for a build slot 1m 40s".
std::vector<std::string> slotNotes(const FleetFacts& facts, const std::string& name)
{
    std::vector<std::string> notes;
    if (name.empty())
        return notes;
    if (const Json& slots = part(facts.status, "slots"); slots.is_array())
        for (const auto& slot : slots)
            if (fieldText(slot, "state") == "held" && fieldText(slot, "holder") == name)
                notes.push_back(std::format("holds slot {} for {}", fieldNumber(slot, "slot"),
                                            spanText(facts.now - fieldNumber(slot, "since"))));
    if (const Json& waiters = part(facts.status, "waiters"); waiters.is_array())
        for (const auto& waiter : waiters)
            if (fieldText(waiter, "holder") == name)
                notes.push_back(
                    std::format("waits for a build slot {}", spanText(facts.now - fieldNumber(waiter, "since"))));
    return notes;
}

std::string joined(const std::vector<std::string>& parts, const std::string& between)
{
    std::string out;
    for (const auto& one : parts)
        if (!one.empty())
            out += (out.empty() ? "" : between) + one;
    return out;
}

Row routerCard(const FleetFacts& facts, const Json& bot)
{
    Row row;
    const std::string id = fieldText(bot, "bot");
    row.title = id + " · router";
    row.state = fieldFlag(bot, "session") ? "working" : "idle";
    const auto found = facts.routers.find(id);
    const Json state = found == facts.routers.end() ? Json(nullptr) : found->second;
    if (!state.is_object()) {
        row.lines.push_back(fieldFlag(bot, "session") ? "no state yet" : "no session");
        return row;
    }
    const Json& seconds = part(state, "model_seconds");
    row.lines.push_back(std::format("model {} · {}",
                                    fieldText(state, "model").empty() ? "none" : fieldText(state, "model"),
                                    seconds.is_number() ? std::format("{:.2f} s per message", seconds.get<double>())
                                                        : std::string("no answer yet")));
    row.lines.push_back(std::format("handed {} · open {} · {} messages", fieldNumber(state, "handed"),
                                    fieldNumber(part(facts.status, "counts"), "open"), fieldNumber(state, "messages")));
    if (!fieldFlag(bot, "session"))
        row.lines.push_back("no session");
    else if (fieldNumber(state, "since") > 0)
        row.lines.push_back(std::format("up {}", spanText(facts.now - fieldNumber(state, "since"))));
    return row;
}

Row botCard(const FleetFacts& facts, const Json& bot)
{
    Row row;
    const std::string id = fieldText(bot, "bot");
    const std::string account = fieldText(bot, "account");
    const Json& task = part(bot, "task");
    const bool session = fieldFlag(bot, "session");
    row.title = std::format("{} · {}", id, account.empty() ? "no account" : account);
    const std::string taskState = fieldText(task, "state");
    row.state = fieldFlag(bot, "cooling_down") ? "error"
        : fieldFlag(task, "needs_owner")       ? "blocked"
        : taskState == "review"                ? "done"
        : task.is_object() && session          ? "working"
                                               : "idle";
    // The window that is nearer to its limit: that one stops new tasks.
    const Json& usage = part(bot, "usage");
    const auto fiveHour = windowUsed(part(usage, "five_hour"));
    const auto sevenDay = windowUsed(part(usage, "seven_day"));
    if (fiveHour || sevenDay)
        row.meter = std::max(fiveHour.value_or(0), sevenDay.value_or(0));
    if (task.is_object())
        row.lines.push_back(joined({fieldText(task, "id") + " " + taskState, fieldText(task, "size"),
                                    cleanText(fieldText(task, "request"), 160)},
                                   " · "));
    else
        row.lines.push_back(session ? "no task" : "no session");
    const std::string models = fieldText(bot, "models");
    const std::string directory = shortDirectory(fieldText(task, "directory"));
    row.lines.push_back(joined({fieldText(bot, "roles").empty() ? std::string("no role") : fieldText(bot, "roles"),
                                fieldText(bot, "agent") + (models.empty() ? "" : " (" + models + ")"),
                                directory.empty() ? "" : "in " + directory},
                               " · "));
    std::string limits = usageLine(bot);
    if (fieldFlag(bot, "cooling_down"))
        limits += std::format(
            " · cooldown until {}{}", clockText(fieldNumber(bot, "cooldown_until")),
            fieldText(bot, "cooldown_reason").empty() ? "" : " (" + fieldText(bot, "cooldown_reason") + ")");
    row.lines.push_back(limits);
    std::vector<std::string> notes = slotNotes(facts, id);
    if (task.is_object()) {
        if (fieldFlag(task, "needs_owner"))
            notes.push_back("waits for you");
        if (facts.reports.contains(fieldText(task, "id")))
            notes.push_back("report sent");
        // The last verifier run: the count of the goals that are met, or that the check failed.
        if (const std::string verdict = fieldText(task, "verify_state"); verdict == "failed")
            notes.push_back("check failed");
        else if (!verdict.empty())
            notes.push_back(
                std::format("{}/{} goals met", fieldNumber(task, "goals_met"), fieldNumber(task, "goals_total")));
        notes.push_back(fieldText(task, "progress"));
    }
    row.lines.push_back(joined(notes, " · "));
    if (!account.empty()) {
        row.varName = "agent_x_account";
        row.varValue = account;
    }
    return row;
}

std::string taskTitle(const Json& task)
{
    std::string line = joined({fieldText(task, "id") + " " + fieldText(task, "state"),
                               fieldText(task, "bot").empty() ? std::string("no bot") : fieldText(task, "bot"),
                               cleanText(fieldText(task, "request"), 120)},
                              " · ");
    if (!fieldText(task, "reason").empty())
        line += std::format(" [{}]", fieldText(task, "reason"));
    if (fieldFlag(task, "needs_owner"))
        line += " [waits for you]";
    return line;
}

Row tasksRow(const FleetFacts& facts)
{
    Row row;
    const Json& counts = part(facts.status, "counts");
    row.title =
        std::format("tasks · {} open · {} done today", fieldNumber(counts, "open"), fieldNumber(counts, "done_today"));
    row.state = "idle";
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks)
            if (fieldText(task, "state") == "open")
                row.lines.push_back(taskTitle(task));
    return row;
}

/// "https://github.com/OWNER/REPO/pull/N" for a pull request of pr-wait, or empty when a part is none.
std::string pullUrl(const Json& pr)
{
    const auto word = [](const std::string& text) {
        return !text.empty() && text.size() <= 100 && text != "." && text != ".."
            && text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
            == std::string::npos;
    };
    const std::string owner = fieldText(pr, "owner");
    const std::string repo = fieldText(pr, "repo");
    const std::int64_t number = fieldNumber(pr, "number");
    if (!word(owner) || !word(repo) || number <= 0)
        return {};
    return std::format("https://github.com/{}/{}/pull/{}", owner, repo, number);
}

/// Calls @p each for every pull request of every run of pr-wait.
template<typename Each>
void forEachPull(const FleetFacts& facts, Each each)
{
    const Json& runs = part(facts.status, "pr_waits");
    if (!runs.is_array())
        return;
    for (const auto& run : runs) {
        const Json& prs = part(run, "prs");
        if (!prs.is_array())
            continue;
        for (const auto& pr : prs)
            if (pr.is_object())
                each(pr);
    }
}

std::string checksText(const Json& pr)
{
    return std::format("{}/{}", fieldNumber(pr, "checks_passed"), fieldNumber(pr, "checks_total"));
}

// The sources of the "Needs you" tab.

/// A task that waits for the owner.
void tasksThatWait(const FleetFacts& facts, std::vector<Row>& rows)
{
    const Json& tasks = part(facts.status, "tasks");
    // The tasks that have the row of a question (ownerItems), from the same items as those rows. And the
    // item of each task that waits after verifier runs with a goal not met: the goals, with the notes.
    std::set<std::string> asked;
    std::map<std::string, Json> notMet;
    if (const Json& items = part(facts.status, "needs"); items.is_array())
        for (const auto& item : items) {
            if (fieldText(item, "kind") == "question")
                asked.insert(fieldText(item, "task"));
            else if (fieldText(item, "kind") == "verify")
                notMet[fieldText(item, "task")] = item;
        }
    // One row for each such task, also for a task that its bot ended as done: that one is not among the
    // active tasks, and the verifier still checks its report.
    for (const auto& [id, item] : notMet) {
        Row row;
        row.title = id + " waits for you";
        row.state = "blocked";
        row.lines = {cleanText(fieldText(item, "request"), 200), cleanText(fieldText(item, "text"), 200)};
        row.varName = "agent_x_task";
        row.varValue = id;
        rows.push_back(std::move(row));
    }
    if (!tasks.is_array())
        return;
    for (const auto& task : tasks) {
        if (notMet.contains(fieldText(task, "id")))
            continue;
        // A task waits for the owner for a question, or after verifier runs with a goal not met. One that
        // waits only for its question has the row of the question.
        const bool verifier = fieldNumber(task, "not_met_streak") >= TaskList::NotMetAsk;
        if (!fieldFlag(task, "needs_owner") || (asked.contains(fieldText(task, "id")) && !verifier))
            continue;
        Row row;
        row.title = fieldText(task, "id") + " waits for you";
        row.state = "blocked";
        row.lines = {cleanText(fieldText(task, "request"), 200), fieldText(task, "reason")};
        row.varName = "agent_x_task";
        row.varValue = fieldText(task, "id");
        rows.push_back(std::move(row));
    }
}

/// The last verifier run of an active task, when it needs no work of the bot: every goal is met ("3/3 goals
/// met · nocti did the work"), or the check failed with its reason. A run with a goal not met is the bot's to
/// correct, and after three in a row the task waits for the owner (tasksThatWait).
void verifierChecks(const FleetFacts& facts, std::vector<Row>& rows)
{
    const Json& tasks = part(facts.status, "tasks");
    if (!tasks.is_array())
        return;
    // A task that waits for the owner after its runs has its row already (tasksThatWait).
    std::set<std::string> waits;
    if (const Json& items = part(facts.status, "needs"); items.is_array())
        for (const auto& item : items)
            if (fieldText(item, "kind") == "verify")
                waits.insert(fieldText(item, "task"));
    for (const auto& task : tasks) {
        const std::string state = fieldText(task, "verify_state");
        if ((state != "met" && state != "failed") || fieldText(task, "state") == "open"
            || waits.contains(fieldText(task, "id")))
            continue;
        Row row;
        row.title = std::format("{}: {}", fieldText(task, "id"), cleanText(fieldText(task, "verify_line"), 100));
        row.state = state == "met" ? "done" : "error";
        row.lines = {
            cleanText(fieldText(task, "request"), 200),
            joined({"verifier",
                    fieldText(task, "verify_bot").empty() ? std::string()
                                                          : "on the account of " + fieldText(task, "verify_bot"),
                    clockText(fieldNumber(task, "verify_at"))},
                   " · ")};
        row.varName = "agent_x_task";
        row.varValue = fieldText(task, "id");
        rows.push_back(std::move(row));
    }
}

/// An open task that no bot can take, with the reason.
void tasksThatStayOpen(const FleetFacts& facts, std::vector<Row>& rows)
{
    const Json& tasks = part(facts.status, "tasks");
    if (!tasks.is_array())
        return;
    for (const auto& task : tasks) {
        if (fieldText(task, "state") != "open" || fieldText(task, "reason").empty() || fieldFlag(task, "needs_owner"))
            continue;
        Row row;
        row.title = std::format("{} stays open: {}", fieldText(task, "id"), fieldText(task, "reason"));
        row.state = "blocked";
        row.lines = {cleanText(fieldText(task, "request"), 200)};
        rows.push_back(std::move(row));
    }
}

/// A pull request of pr-wait that has its result: its checks passed, or it ended badly.
void pullResults(const FleetFacts& facts, std::vector<Row>& rows)
{
    forEachPull(facts, [&](const Json& pr) {
        const std::string result = fieldText(pr, "result");
        if (result.empty() || result == "merged")
            return;
        const bool passed = result == "passed" || result == "no-checks";
        Row row;
        row.title = passed ? std::format("{}: checks passed {}", fieldText(pr, "pr"), checksText(pr))
                           : std::format("{}: {}", fieldText(pr, "pr"), result);
        row.state = passed ? "done" : "error";
        row.lines = {std::format("pr-wait · {} checks passed", checksText(pr))};
        if (const std::string url = pullUrl(pr); !url.empty())
            row.actions.push_back({"Show PR", {"xdg-open", url}});
        rows.push_back(std::move(row));
    });
}

/// What Needs.h lists for the owner: a question of a task with one action for each of its first answers, a
/// build slot that one run holds too long, and a call that a rule of the ask hook stopped. The row of a
/// stopped call has the reason of the rule, never the command: Agent Fleet shows the call itself, and
/// withholds one with a secret.
void ownerItems(const FleetFacts& facts, std::vector<Row>& rows)
{
    const Json& items = part(facts.status, "needs");
    if (!items.is_array())
        return;
    for (const auto& item : items) {
        const std::string kind = fieldText(item, "kind");
        const std::string bot = fieldText(item, "bot");
        const std::string task = fieldText(item, "task");
        Row row;
        row.state = "blocked";
        if (kind == "question") {
            row.title = joined({task, bot.empty() ? std::string("a bot asks") : bot + " asks"}, " · ");
            row.lines.push_back(cleanText(fieldText(item, "text"), 200));
            std::size_t answers = 0;
            if (const Json& actions = part(item, "actions"); actions.is_array())
                for (const auto& action : actions) {
                    const Json& words = part(action, "argv");
                    std::vector<std::string> argv;
                    if (words.is_array())
                        for (const auto& word : words)
                            if (word.is_string())
                                argv.push_back(word.get<std::string>());
                    // The command line of Needs.h starts with the name of the program: the row names this one.
                    if (!argv.empty())
                        argv[0] = facts.program;
                    // A word with a control character is no action: a row holds none, also in a command line.
                    // This counts for an answer and for the path of the program. A line of the row then
                    // names the command of another answer.
                    const bool clean = std::all_of(argv.begin(), argv.end(), [](const std::string& word) {
                        return cleanText(word, 4096) == word;
                    });
                    if (argv.empty() || argv.size() != words.size() || argv.size() > 64 || !clean
                        || cleanText(fieldText(action, "label"), RowLimits::ActionTitle).empty()) {
                        answers = RowLimits::Actions + 1;
                        continue;
                    }
                    ++answers;
                    row.actions.push_back({fieldText(action, "label"), std::move(argv)});
                }
            // A row has 4 actions. Another answer goes through the command, or the menu of the task.
            if (answers == 0 || answers > RowLimits::Actions)
                row.lines.push_back(std::format("another answer: nocti tasks answer {} --question {} TEXT", task,
                                                fieldNumber(item, "question")));
        } else if (kind == "slot") {
            row.title = fieldText(item, "text");
            row.lines.push_back(joined({"build slot", bot}, " · "));
        } else if (kind == "ask") {
            row.title = joined(
                {task, bot.empty() ? std::string("a bot asks before a call") : bot + " asks before a call"}, " · ");
            row.lines.push_back(cleanText(fieldText(item, "reason"), 200));
        } else {
            continue;
        }
        if (!task.empty()) {
            row.varName = "agent_x_task";
            row.varValue = task;
        }
        rows.push_back(std::move(row));
    }
}

/// A notice that belongs to no task: the route has no model, the router missed messages. A notice of a task
/// shows with its task (tasksThatStayOpen), a held slot with the items of the owner (ownerItems), and a
/// cooldown ends by itself. A notice with a key stays until what it says is over. One with no key is
/// never closed, so it shows for 24 hours.
void notices(const FleetFacts& facts, std::vector<Row>& rows)
{
    const Json& all = part(facts.status, "notices");
    if (!all.is_array())
        return;
    for (const auto& notice : all) {
        const std::string kind = fieldText(notice, "kind");
        if (!notice.is_object() || kind == "cooldown" || kind == "slot" || part(notice, "task").is_string()
            || (fieldText(notice, "key").empty() && facts.now - fieldNumber(notice, "created") > 86400))
            continue;
        Row row;
        row.title = fieldText(notice, "text");
        row.state = "blocked";
        row.lines = {joined(
            {fieldText(notice, "kind"), fieldText(notice, "bot"), clockText(fieldNumber(notice, "created"))}, " · ")};
        rows.push_back(std::move(row));
    }
}

Json panelRow(const std::string& text, const std::string& state)
{
    return {{"text", cleanText(text, 240)}, {"state", state}};
}

constexpr std::size_t PanelRows = 32; ///< of one tab of the panel

void addPanelRow(Json& rows, Json row)
{
    if (rows.size() < PanelRows)
        rows.push_back(std::move(row));
}

Json slotsTab(const FleetFacts& facts)
{
    Json rows = Json::array();
    const Json& slots = part(facts.status, "slots");
    std::int64_t held = 0;
    if (slots.is_array()) {
        for (const auto& slot : slots) {
            const std::string state = fieldText(slot, "state");
            const std::int64_t number = fieldNumber(slot, "slot");
            held += state != "free";
            Json row;
            if (state == "held") {
                const std::int64_t idle = fieldNumber(slot, "idle_seconds");
                row = panelRow(
                    std::format(
                        "{:<5} {:<20} {:<8} {:<10} {}", number,
                        cleanText(fieldText(slot, "holder").empty() ? "no name" : fieldText(slot, "holder"), 20),
                        spanText(facts.now - fieldNumber(slot, "since")),
                        fieldFlag(slot, "exclusive") ? std::string("exclusive")
                            : idle >= 360            ? std::format("idle {}m", idle / 60)
                                                     : std::string("runs"),
                        commandLine(slot, 120)),
                    idle >= 360 ? "blocked" : "working");
            } else if (state == "free") {
                row = panelRow(std::format("{:<5} free", number), "idle");
            } else {
                row = panelRow(std::format("{:<5} held with no record", number), "error");
            }
            row["slot"] = number;
            addPanelRow(rows, std::move(row));
        }
        if (const Json& waiters = part(facts.status, "waiters"); waiters.is_array())
            for (const auto& waiter : waiters)
                addPanelRow(
                    rows,
                    panelRow(std::format(
                                 "{:<5} {:<20} {:<8} {:<10} {}", "-",
                                 cleanText(
                                     fieldText(waiter, "holder").empty() ? "no name" : fieldText(waiter, "holder"), 20),
                                 spanText(facts.now - fieldNumber(waiter, "since")), "waits", commandLine(waiter, 120)),
                             "blocked"));
    } else {
        addPanelRow(rows, panelRow("unknown: run-slot gave no answer (nocti tasks set work-root DIR)", "error"));
    }
    return {{"label", slots.is_array() ? std::format("Slots {}/{}", held, slots.size()) : std::string("Slots ?")},
            {"header", std::format("{:<5} {:<20} {:<8} {:<10} {}", "Slot", "Holder", "Time", "State", "Command")},
            {"rows", std::move(rows)}};
}

Json boardTab(const FleetFacts& facts)
{
    Json rows = Json::array();
    std::size_t count = 0;
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks) {
            const std::string id = fieldText(task, "id");
            const std::string state = fieldText(task, "state");
            ++count;
            const auto add = [&](const std::string& text, const std::string& rowState) {
                Json row = panelRow(text, rowState);
                row["task"] = id;
                addPanelRow(rows, std::move(row));
            };
            add(std::format("{:<6} {:<8} {:<10} {}", id, state,
                            cleanText(fieldText(task, "bot").empty() ? "no bot" : fieldText(task, "bot"), 10),
                            cleanText(fieldText(task, "request"), 160)),
                fieldFlag(task, "needs_owner") || (state == "open" && !fieldText(task, "reason").empty()) ? "blocked"
                    : state == "open"                                                                     ? "idle"
                    : state == "review"                                                                   ? "done"
                                                                                                          : "working");
            if (!fieldText(task, "reason").empty())
                add(std::format("{:<6} stays open: {}", "", fieldText(task, "reason")), "blocked");
            if (const auto question = facts.questions.find(id); question != facts.questions.end())
                add(std::format("{:<6} asks: {}", "", cleanText(question->second, 160)), "blocked");
            if (facts.reports.contains(id))
                add(std::format("{:<6} report sent", ""), "done");
            if (const std::string line = fieldText(task, "verify_line"); !line.empty())
                add(std::format("{:<6} verifier: {}", "", cleanText(line, 160)),
                    fieldText(task, "verify_state") == "met"          ? "done"
                        : fieldText(task, "verify_state") == "failed" ? "error"
                                                                      : "blocked");
        }
    return {{"label", std::format("Board {}", count)},
            {"header", std::format("{:<6} {:<8} {:<10} {}", "Task", "State", "Bot", "Request")},
            {"rows", std::move(rows)}};
}

Json pullsTab(const FleetFacts& facts)
{
    Json rows = Json::array();
    std::size_t count = 0;
    const bool known = part(facts.status, "pr_waits").is_array();
    forEachPull(facts, [&](const Json& pr) {
        ++count;
        const std::string result = fieldText(pr, "result");
        const bool bad = !result.empty() && result != "merged" && result != "passed" && result != "no-checks";
        Json row = panelRow(std::format("{:<28} {:<12} {:<7} {}", cleanText(fieldText(pr, "pr"), 28),
                                        result.empty() ? "waiting" : cleanText(result, 12), checksText(pr),
                                        fieldFlag(pr, "waits_for_merge") ? "merges when green" : ""),
                            bad ? "error"
                                : result.empty() ? "working"
                                                 : "done");
        if (const std::string url = pullUrl(pr); !url.empty())
            row["url"] = url;
        addPanelRow(rows, std::move(row));
    });
    if (!known)
        addPanelRow(rows, panelRow("unknown: pr-wait gave no answer (nocti tasks set work-root DIR)", "error"));
    return {{"label", known ? std::format("PR waits {}", count) : std::string("PR waits ?")},
            {"header", std::format("{:<28} {:<12} {:<7} {}", "Pull request", "Result", "Checks", "")},
            {"rows", std::move(rows)}};
}

Json noticesTab(const FleetFacts& facts)
{
    Json rows = Json::array();
    if (const Json& all = part(facts.status, "notices"); all.is_array())
        for (const auto& notice : all) {
            if (!notice.is_object())
                continue;
            Json row =
                panelRow(std::format("{:<6} {:<9} {:<10} {}", clockText(fieldNumber(notice, "created")),
                                     cleanText(fieldText(notice, "kind"), 9), cleanText(fieldText(notice, "bot"), 10),
                                     cleanText(fieldText(notice, "text"), 180)),
                         fieldText(notice, "kind") == "cooldown" ? "idle" : "blocked");
            if (part(notice, "task").is_string())
                row["task"] = part(notice, "task");
            addPanelRow(rows, std::move(row));
        }
    const std::size_t count = rows.size();
    return {{"label", std::format("Notices {}", count)},
            {"header", std::format("{:<6} {:<9} {:<10} {}", "Time", "Kind", "Bot", "Notice")},
            {"rows", std::move(rows)}};
}

/// "tavi → nocti · small request · by model 0.93": who gave the task to whom, and what decided its route.
std::string requestLine(const Json& task)
{
    const std::string bot = fieldText(task, "bot");
    const std::string source = fieldText(task, "source");
    const std::string from = source == "cli" ? "you" : source == "tool" || source == bot ? "" : source;
    std::string line = from.empty() ? bot : from + " → " + bot;
    line += std::format(" · {}request", fieldText(task, "size").empty() ? "" : fieldText(task, "size") + " ");
    if (const std::string step = fieldText(task, "route_step"); !step.empty()) {
        line += " · by " + step;
        if (const Json& probability = part(task, "route_probability"); probability.is_number())
            line += std::format(" {:.2f}", probability.get<double>());
    }
    return line;
}

/// The directories of the folders in @p directory, by name.
std::vector<std::string> foldersOf(const std::string& directory)
{
    std::vector<std::string> names;
    std::error_code failed;
    for (std::filesystem::directory_iterator entry(directory, failed), last; !failed && entry != last;
         entry.increment(failed)) {
        std::error_code unknown;
        if (entry->is_directory(unknown) && !unknown)
            names.push_back(entry->path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace

std::string cleanText(const std::string& text, std::size_t bytes)
{
    static const std::string ellipsis = "…";
    std::string out;
    std::size_t fit = 0; ///< the longest start of the line that leaves room for the ellipsis
    bool cut = false;
    for (std::size_t at = 0; at < text.size();) {
        char32_t c = nextCharacter(text, at);
        if (hidden(c))
            c = ' ';
        std::string one;
        appendCharacter(one, c);
        if (out.size() + one.size() > bytes) {
            cut = true;
            break;
        }
        out += one;
        if (out.size() + ellipsis.size() <= bytes)
            fit = out.size();
    }
    if (cut) {
        out.resize(fit);
        if (bytes >= ellipsis.size())
            out += ellipsis;
    }
    return out;
}

Json rowsJson(const std::vector<Row>& rows)
{
    std::vector<Json> made;
    made.reserve(rows.size());
    for (const auto& row : rows)
        made.push_back(rowJson(row));
    const auto build = [&](std::size_t keep) {
        Json list = Json::array();
        for (std::size_t i = 0; i < keep; ++i)
            list.push_back(made[i]);
        if (keep < made.size())
            list.push_back({{"title", std::format("and {} more", made.size() - keep)}, {"state", "idle"}});
        return Json{{"rows", std::move(list)}};
    };
    std::size_t keep = made.size() > RowLimits::Rows ? RowLimits::Rows - 1 : made.size();
    for (;; --keep) {
        Json out = build(keep);
        // One byte is for the line end that the command prints.
        if (keep == 0 || dumped(out).size() < RowLimits::Bytes)
            return out;
    }
}

std::string rowsText(const std::vector<Row>& rows)
{
    return dumped(rowsJson(rows)) + "\n";
}

FleetFacts gatherFleet(TaskList& tasks, const StatusSources& sources)
{
    FleetFacts facts;
    facts.status = gatherStatus(tasks, sources);
    facts.now = sources.now;
    facts.root = sources.root;
    for (const auto& bot : tasks.bots()) {
        if (bot.agent != "router")
            continue;
        Json state = nullptr;
        if (!bot.stateDir.empty())
            if (const auto text = Bots::readFile(bot.stateDir + "/router.json"))
                if (Json parsed = Json::parse(*text, nullptr, false); parsed.is_object())
                    state = std::move(parsed);
        facts.routers[bot.bot] = std::move(state);
    }
    for (const auto& task : tasks.list("active")) {
        if (tasks.report(task.id))
            facts.reports[task.name()] = true;
        for (const auto& question : tasks.questions(task.id))
            if (!question.answer) {
                facts.questions[task.name()] = question.question;
                break;
            }
    }
    for (const auto& setting : listSettings())
        facts.settings[setting.key] = tasks.setting(setting.key);
    return facts;
}

std::vector<Row> botRows(const FleetFacts& facts)
{
    std::vector<Row> rows;
    const Json& bots = part(facts.status, "bots");
    if (bots.is_array()) {
        for (const auto& bot : bots)
            if (isRouter(bot))
                rows.push_back(routerCard(facts, bot));
        for (const auto& bot : bots)
            if (!isRouter(bot))
                rows.push_back(botCard(facts, bot));
    }
    rows.push_back(tasksRow(facts));
    return rows;
}

std::vector<Row> topbarRows(const FleetFacts& facts)
{
    std::vector<Row> rows;
    Row slotsRow;
    if (const Json& slots = part(facts.status, "slots"); slots.is_array()) {
        std::int64_t held = 0;
        for (const auto& slot : slots)
            held += fieldText(slot, "state") != "free";
        const Json& waiters = part(facts.status, "waiters");
        const std::size_t waits = waiters.is_array() ? waiters.size() : 0;
        slotsRow.title = std::format("slots {}/{} held", held, slots.size());
        if (waits > 0)
            slotsRow.title += std::format(" · {} {}", waits, waits == 1 ? "waits" : "wait");
        slotsRow.state = waits > 0 ? "blocked" : held > 0 ? "working" : "idle";
    } else {
        slotsRow.title = "slots unknown";
        slotsRow.state = "error";
    }
    rows.push_back(std::move(slotsRow));
    // The mux daemon does not tell when it started: the oldest session of a bot stands for it.
    const Json& sessions = part(facts.status, "sessions");
    const Json& bots = part(facts.status, "bots");
    std::int64_t oldest = 0;
    if (sessions.is_array())
        for (const auto& session : sessions) {
            bool ofBot = fieldFlag(session, "agent");
            const std::string name = fieldText(session, "name");
            if (bots.is_array())
                for (const auto& bot : bots) {
                    // "nocti", and "nocti:fix-x" of a spawn into a worktree, but not "noctiluca".
                    const std::string id = fieldText(bot, "bot");
                    const bool named = !id.empty() && name.starts_with(id)
                        && (name.size() == id.size() || !std::isalnum(static_cast<unsigned char>(name[id.size()])));
                    ofBot = ofBot || named;
                }
            const std::int64_t created = fieldNumber(session, "created");
            if (ofBot && created > 0 && (oldest == 0 || created < oldest))
                oldest = created;
        }
    if (oldest > 0) {
        Row age;
        age.title = std::format("bots up {}", spanText(facts.now - oldest));
        age.state = "idle";
        rows.push_back(std::move(age));
    }
    return rows;
}

const std::vector<RowSource>& needsSources()
{
    static const std::vector<RowSource> sources = {tasksThatWait,     ownerItems,  verifierChecks,
                                                   tasksThatStayOpen, pullResults, notices};
    return sources;
}

std::vector<Row> needsRows(const FleetFacts& facts)
{
    std::vector<Row> rows;
    for (const RowSource source : needsSources())
        source(facts, rows);
    return rows;
}

Json panelJson(const FleetFacts& facts)
{
    Json out;
    out["tabs"] = {{"slots", slotsTab(facts)},
                   {"board", boardTab(facts)},
                   {"pr_waits", pullsTab(facts)},
                   {"notices", noticesTab(facts)}};
    out["requests"] = Json::object();
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks)
            if (fieldText(task, "state") != "open" && !fieldText(task, "bot").empty() && out["requests"].size() < 32)
                out["requests"][fieldText(task, "id")] = {{"line", cleanText(requestLine(task), 160)},
                                                          {"text", cleanText(fieldText(task, "request"), 400)}};
    out["slots"] = Json::array();
    if (const Json& slots = part(facts.status, "slots"); slots.is_array())
        for (const auto& slot : slots) {
            if (out["slots"].size() == 16)
                break;
            const std::string state = fieldText(slot, "state");
            out["slots"].push_back({{"slot", fieldNumber(slot, "slot")},
                                    {"state", cleanText(state, 16)},
                                    {"holder", cleanText(fieldText(slot, "holder"), 40)},
                                    // run-slot --free refuses an exclusive run, and stops nothing without a record.
                                    {"free", state == "held" && !fieldFlag(slot, "exclusive")}});
        }
    out["settings"] = Json::object();
    for (const auto& setting : listSettings())
        if (setting.values.starts_with("on or off"))
            if (const auto value = facts.settings.find(setting.key); value != facts.settings.end())
                out["settings"][setting.key] = value->second;
    out["tools"] = facts.root.empty() ? Json(nullptr)
                                      : Json{{"run_slot", facts.root + "/workspace/tools/run-slot"},
                                             {"change", facts.root + "/workspace/tools/change"}};
    return out;
}

Json taskListJson(const std::vector<Task>& tasks, const std::vector<BotRow>& bots, const std::vector<Question>& open)
{
    Json out = {{"tasks", Json::array()}, {"bots", Json::array()}};
    // A select dialog of Afterglow takes 500 rows: the newest tasks stay, in the order of the list.
    constexpr std::size_t Most = 500;
    for (std::size_t i = tasks.size() > Most ? tasks.size() - Most : 0; i < tasks.size(); ++i) {
        const Task& task = tasks[i];
        const Json row = toJson(task);
        Json prs = Json::array();
        for (const auto& pr : task.prs)
            if (prs.size() < 8)
                prs.push_back(cleanText(pr, 100));
        Json entry = {{"id", task.name()},
                      {"title", cleanText(taskTitle(row), 300)},
                      {"state", task.state},
                      {"active", task.active()},
                      {"bot", cleanText(task.bot, 64)},
                      // A path is not cut: one that is too long for a view is left out.
                      {"directory", task.directory.size() <= 1024 ? task.directory : std::string()},
                      {"prs", std::move(prs)},
                      {"question", nullptr}};
        for (const auto& question : open)
            if (question.task == task.id) {
                entry["question"] = {{"number", question.id}, {"text", cleanText(question.question, 200)}};
                break;
            }
        out["tasks"].push_back(std::move(entry));
    }
    for (const auto& bot : bots)
        if (bot.agent != "router")
            out["bots"].push_back(bot.bot);
    return out;
}

Json spawnJson(const FleetFacts& facts)
{
    Json out = {{"bots", Json::array()}, {"tasks", Json::array()}, {"worktrees", Json::array()}};
    if (const Json& bots = part(facts.status, "bots"); bots.is_array())
        for (const auto& bot : bots) {
            if (isRouter(bot))
                continue;
            const bool locked = fieldFlag(bot, "session");
            std::string title =
                joined({fieldText(bot, "bot"), fieldText(bot, "agent"),
                        fieldText(bot, "account").empty() ? std::string("no account") : fieldText(bot, "account"),
                        usageLine(bot),
                        fieldFlag(bot, "cooling_down")
                            ? std::format("cooldown until {}", clockText(fieldNumber(bot, "cooldown_until")))
                            : std::string(),
                        locked ? "lock held: a session runs" : "free"},
                       " · ");
            out["bots"].push_back({{"id", fieldText(bot, "bot")},
                                   {"agent", fieldText(bot, "agent")},
                                   {"locked", locked},
                                   {"title", cleanText(title, 300)}});
        }
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks)
            if (fieldText(task, "state") == "open" && out["tasks"].size() < 200)
                out["tasks"].push_back({{"id", fieldText(task, "id")},
                                        {"bot", fieldText(task, "bot")},
                                        {"title", cleanText(taskTitle(task), 300)}});
    out["root"] = facts.root;
    out["workspace"] = nullptr;
    out["change"] = nullptr;
    if (!facts.root.empty()) {
        std::error_code unknown;
        if (std::filesystem::is_directory(facts.root + "/workspace", unknown)) {
            out["workspace"] = facts.root + "/workspace";
            out["change"] = facts.root + "/workspace/tools/change";
        }
        const std::string sets = facts.root + "/.worktrees";
        for (const auto& set : foldersOf(sets))
            for (const auto& repo : foldersOf(sets + "/" + set))
                if (out["worktrees"].size() < 200)
                    out["worktrees"].push_back(
                        {{"path", sets + "/" + set + "/" + repo}, {"title", cleanText(set + "/" + repo, 200)}});
    }
    return out;
}

} // namespace Nocti
