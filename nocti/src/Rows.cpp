// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Rows.h"

#include "DirCheck.h"
#include "SlotWatch.h"

#include "Files.h"
#include "Usage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <set>
#include <string_view>
#include <utility>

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

const std::set<std::string>& livenessStates()
{
    static const std::set<std::string> states = {"works", "waits", "quiet", "gone"};
    return states;
}

const std::set<std::string>& tones()
{
    static const std::set<std::string> known = {"muted", "strong", "accent", "working", "blocked",
                                                "done",  "error",  "idle",   "violet"};
    return known;
}

/// A rich text for Agent Fleet: a plain string for one span with no tone, else a list of spans. The text of all
/// spans together is cut to @p bytes, and empty spans go.
Json richJson(const Rich& text, std::size_t bytes)
{
    if (text.spans.size() == 1 && text.spans[0].tone.empty())
        return cleanText(text.spans[0].text, bytes);
    Json spans = Json::array();
    std::size_t used = 0;
    for (const auto& span : text.spans) {
        if (spans.size() == RowLimits::Spans || used >= bytes)
            break;
        const std::string clean = cleanText(span.text, bytes - used);
        // An empty result of a text that is not empty is a cut with no room for "…": nothing comes after it.
        if (clean.empty()) {
            if (!span.text.empty())
                break;
            continue;
        }
        used += clean.size();
        Json one = {{"text", clean}};
        if (tones().contains(span.tone))
            one["tone"] = span.tone;
        spans.push_back(std::move(one));
        // A span that was cut ends in "…": nothing comes after it.
        if (clean != cleanText(span.text, span.text.size() * 3 + 3)) // a bad byte becomes U+FFFD, 3 bytes
            break;
    }
    return spans;
}

bool blank(const Json& rich)
{
    if (rich.is_string())
        return rich.get<std::string>().find_first_not_of(' ') == std::string::npos;
    return std::all_of(rich.begin(), rich.end(), [](const Json& span) {
        return span.value("text", std::string()).find_first_not_of(' ') == std::string::npos;
    });
}

/// One character for the icon of a row: at most 4 bytes, no space and no control character.
bool oneCharacter(const std::string& text)
{
    if (text.empty() || text.size() > 4 || cleanText(text, 4) != text || text.find(' ') != std::string::npos)
        return false;
    std::size_t at = 0;
    nextCharacter(text, at);
    return at == text.size();
}

Json rowJson(const Row& row)
{
    Json out = Json::object();
    Json title = richJson(row.title, RowLimits::Title);
    // Agent Fleet refuses the whole output for a row with no title.
    out["title"] = blank(title) ? Json("-") : std::move(title);
    if (rowStates().contains(row.state))
        out["state"] = row.state;
    if (oneCharacter(row.icon))
        out["icon"] = row.icon;
    if (const std::string badge = cleanText(row.badge, RowLimits::Badge); !badge.empty())
        out["badge"] = badge;
    if (row.meter) {
        out["meter"] = std::clamp(*row.meter, 0, 100);
        if (const std::string label = cleanText(row.meterLabel, RowLimits::MeterLabel); !label.empty())
            out["meter_label"] = label;
    }
    Json lines = Json::array();
    for (const auto& line : row.lines) {
        if (lines.size() == RowLimits::Lines)
            break;
        if (Json clean = richJson(line, RowLimits::Line); !blank(clean))
            lines.push_back(std::move(clean));
    }
    if (!lines.empty())
        out["lines"] = std::move(lines);
    // A link must name the variable as the pane has it: a value that a cut would change links nothing.
    if (!row.varName.empty() && !row.varValue.empty() && cleanText(row.varName, RowLimits::Var) == row.varName
        && cleanText(row.varValue, RowLimits::Var) == row.varValue) {
        out["pane_var"] = {{"name", row.varName}, {"value", row.varValue}};
        if (row.paneDetails)
            out["pane_details"] = true;
    }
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
        Json one = {{"title", name}, {"argv", action.argv}};
        if (const std::string prompt = cleanText(action.prompt, RowLimits::Prompt); !prompt.empty())
            one["prompt"] = prompt;
        actions.push_back(std::move(one));
    }
    if (!actions.empty()) {
        out["actions"] = std::move(actions);
        if (row.options)
            out["layout"] = "options";
    }
    if (const std::string footer = cleanText(row.footer, RowLimits::Footer); !footer.empty())
        out["footer"] = footer;
    if (row.mergeRequest)
        out["merge"] = "request";
    if (livenessStates().contains(row.liveness)) {
        out["liveness"] = row.liveness;
        out["ended"] = row.ended;
    } else if (row.ended) {
        out["ended"] = true;
    }
    return out;
}

std::string dumped(const Json& value)
{
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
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

std::string joined(const std::vector<std::string>& parts, const std::string& between)
{
    std::string out;
    for (const auto& one : parts)
        if (!one.empty())
            out += (out.empty() ? "" : between) + one;
    return out;
}

/// "Nocti" for the bot "nocti": the name of a bot in a view.
std::string displayName(const std::string& id)
{
    if (id.empty())
        return id;
    std::string name = id;
    name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

/// The tone of a used percentage: error at the usage stop of the list, blocked from 80, else none.
std::string usageTone(int used, int stop)
{
    return used >= stop ? "error" : used >= 80 ? "blocked" : "";
}

/// "34% 2m ago" for a window of the status JSON, with the tone of its percentage, or empty when unknown.
std::vector<Span> windowSpans(const Json& window, int stop)
{
    const auto used = windowUsed(window);
    if (!used)
        return {};
    return {{std::format("{}%", *used), usageTone(*used, stop)},
            {std::format(" {} ago", spanText(fieldNumber(window, "age"))), {}}};
}

/// "5h 34% 2m ago · 7d 62% 2m ago": only known windows of the bot with their age; empty when neither is known.
Rich usageRich(const Json& bot, int stop)
{
    const Json& usage = part(bot, "usage");
    auto five = windowSpans(part(usage, "five_hour"), stop);
    auto seven = windowSpans(part(usage, "seven_day"), stop);
    Rich out;
    if (!five.empty()) {
        out.spans.push_back({"5h ", {}});
        for (auto& span : five)
            out.spans.push_back(std::move(span));
    }
    if (!seven.empty()) {
        out.spans.push_back({out.spans.empty() ? "7d " : " · 7d ", {}});
        for (auto& span : seven)
            out.spans.push_back(std::move(span));
    }
    return out;
}

Row routerCard(const FleetFacts& facts, const Json& bot)
{
    Row row;
    const std::string id = fieldText(bot, "bot");
    const bool session = fieldFlag(bot, "session");
    const std::string liveness = fieldText(bot, "liveness");
    const bool ended = fieldFlag(bot, "ended") || liveness == "gone";
    const bool liveSession = session && !ended;
    row.title = Rich{{displayName(id), {}}, {" router · local model", "muted"}};
    row.state = liveSession ? "working" : "idle";
    row.icon = "◆";
    if (livenessStates().contains(liveness)) {
        row.liveness = liveness;
        row.ended = ended;
    }
    const auto found = facts.routers.find(id);
    const Json state = found == facts.routers.end() ? Json(nullptr) : found->second;
    if (!state.is_object()) {
        row.lines.push_back(Rich{{liveSession ? "no state yet" : "no session", liveSession ? "" : "error"}});
        return row;
    }
    const Json& seconds = part(state, "model_seconds");
    row.lines.push_back(
        joined({fieldText(state, "model").empty() ? std::string("no model") : fieldText(state, "model"),
                fieldText(state, "score"),
                seconds.is_number() ? std::format("{:.2f} s", seconds.get<double>()) : std::string("no answer yet")},
               " · "));
    row.lines.push_back(std::format("routed {} today · {} open", fieldNumber(bot, "routed_today"),
                                    fieldNumber(part(facts.status, "counts"), "open")));
    if (!liveSession)
        row.lines.push_back(Rich{{"no session", "error"}});
    return row;
}

/// "worktree", "workspace" or "no directory": where the task of a bot runs.
std::string placeOf(const std::string& directory)
{
    if (directory.empty())
        return "no directory";
    if (directory.find("/.worktrees/") != std::string::npos)
        return "worktree";
    if (std::filesystem::path(directory).filename() == "workspace")
        return "workspace";
    return "checkout";
}

/// The mark of a task in review, in the tone violet: it waits for its checks or for a review, not for the bot
/// and not for the owner. Agent Fleet has no such state, so a card in review is `idle` with this icon.
constexpr const char* ReviewMark = "◔";

Row botCard(const FleetFacts& facts, const Json& bot)
{
    Row row;
    const std::string id = fieldText(bot, "bot");
    const std::string account = fieldText(bot, "account");
    const Json& task = part(bot, "task");
    const Json& allTasks = part(bot, "tasks");
    const std::size_t taskCount = allTasks.is_array() ? allTasks.size() : (task.is_object() ? 1U : 0U);
    const bool session = fieldFlag(bot, "session");
    const std::string liveness = fieldText(bot, "liveness");
    const bool ended = fieldFlag(bot, "ended") || liveness == "gone";
    const bool liveSession = session && !ended;
    const std::string taskId = fieldText(task, "id");
    row.title = Rich{{displayName(id), {}}, {" " + (account.empty() ? std::string("no account") : account), "muted"}};
    const std::string taskState = fieldText(task, "state");
    bool asks = facts.questionCounts.contains(taskId);
    bool anyNeedsOwner = fieldFlag(task, "needs_owner");
    bool anyWorking = taskState == "working" || taskState == "claimed";
    if (allTasks.is_array()) {
        for (const auto& t : allTasks) {
            const std::string tid = fieldText(t, "id");
            asks = asks || facts.questionCounts.contains(tid);
            anyNeedsOwner = anyNeedsOwner || fieldFlag(t, "needs_owner");
            const std::string ts = fieldText(t, "state");
            anyWorking = anyWorking || ts == "working" || ts == "claimed";
        }
    }
    row.state = fieldFlag(bot, "cooling_down") ? "error"
        : anyNeedsOwner || asks                ? "blocked"
        : anyWorking && liveSession            ? "working"
                                               : "idle";
    if (livenessStates().contains(liveness)) {
        row.liveness = liveness;
        row.ended = ended;
    }
    row.badge = taskCount > 1 ? std::format("{} tasks", taskCount) : taskId;
    // The roles, where the task runs, and the goals that are met.
    const std::string roles = fieldText(bot, "roles").empty() ? std::string("no role") : fieldText(bot, "roles");
    if (taskCount > 1 && allTasks.is_array()) {
        std::size_t shown = 0;
        for (const auto& t : allTasks) {
            if (shown >= 4)
                break;
            ++shown;
            const std::string tid = fieldText(t, "id");
            const std::string ts = fieldText(t, "state");
            const std::string mark = ts == "review" ? std::string(ReviewMark) + " " : "● ";
            const std::string tone = ts == "review" ? "violet" : "working";
            const std::string summary = !fieldText(t, "progress").empty() ? cleanText(fieldText(t, "progress"), 72)
                                                                          : cleanText(fieldText(t, "request"), 72);
            const std::int64_t gTotal = fieldNumber(t, "goals_total");
            Rich line{{mark, tone}, {tid + " ", "accent"}, {summary, {}}};
            if (gTotal > 0)
                line.spans.push_back({std::format(" ({}/{})", fieldNumber(t, "goals_met"), gTotal), "muted"});
            row.lines.push_back(std::move(line));
        }
    } else if (task.is_object()) {
        const std::int64_t goals = fieldNumber(task, "goals_total");
        row.lines.push_back(joined(
            {roles, placeOf(fieldText(task, "directory")),
             goals > 0 ? std::format("{}/{} done", fieldNumber(task, "goals_met"), goals) : std::string("no plan")},
            " · "));
        if (const std::string progress = fieldText(task, "progress"); !progress.empty())
            row.lines.push_back("on: " + cleanText(progress, 120));
        if (const std::string directory = shortDirectory(fieldText(task, "directory")); !directory.empty())
            row.lines.push_back("⎇ " + directory);
    } else {
        row.lines.push_back(joined({roles, liveSession ? "no task" : "no session"}, " · "));
    }
    // The context of the last session, as the status line chain wrote it.
    if (const auto context = windowUsed(part(part(bot, "usage"), "context"))) {
        row.meter = *context;
        row.meterLabel = "context";
    }
    if (Rich usage = usageRich(bot, facts.usageStop); !usage.empty())
        row.lines.push_back(std::move(usage));
    if (fieldFlag(bot, "cooling_down"))
        row.lines.push_back(
            Rich{{std::format(
                      "cooldown until {}{}", dayClockText(fieldNumber(bot, "cooldown_until"), facts.now),
                      fieldText(bot, "cooldown_reason").empty() ? "" : " (" + fieldText(bot, "cooldown_reason") + ")"),
                  "error"}});
    // The notes: the build slots, the questions, what waits for the owner and the report.
    if (const Json& slots = part(facts.status, "slots"); slots.is_array())
        for (const auto& slot : slots)
            if (fieldText(slot, "state") == "held" && slotHolderBot(fieldText(slot, "holder")) == id) {
                const std::int64_t idle = fieldNumber(slot, "idle_seconds");
                if (idle >= 360)
                    row.lines.push_back(Rich{{std::format("holds slot {} · ", fieldNumber(slot, "slot")), {}},
                                             {std::format("idle {}m", idle / 60), "error"}});
                else
                    row.lines.push_back(std::format("holds slot {} · {}", fieldNumber(slot, "slot"),
                                                    spanText(facts.now - fieldNumber(slot, "since"))));
            }
    if (const Json& waiters = part(facts.status, "waiters"); waiters.is_array())
        for (const auto& waiter : waiters)
            if (slotHolderBot(fieldText(waiter, "holder")) == id)
                row.lines.push_back(Rich{
                    {"! ", "error"},
                    {std::format("waits for a build slot · {}", spanText(facts.now - fieldNumber(waiter, "since"))),
                     {}}});
    // A call that the ask rules stopped: its reason, never its command.
    bool stopped = false;
    if (const Json& items = part(facts.status, "needs"); items.is_array())
        for (const auto& item : items)
            if (fieldText(item, "kind") == "ask" && fieldText(item, "bot") == id && !stopped) {
                stopped = true;
                const std::string reason = fieldText(item, "reason");
                row.lines.push_back(
                    Rich{{"▲ asks before a call · " + cleanText(reason.substr(0, reason.find(':')), 80), "blocked"}});
            }
    if (stopped && row.state != "error")
        row.state = "blocked";
    if (row.state == "idle" && task.is_object() && !anyWorking)
        row.icon = ReviewMark;
    if (asks) {
        std::int64_t count = 0;
        if (allTasks.is_array() && !allTasks.empty()) {
            for (const auto& t : allTasks)
                if (const auto it = facts.questionCounts.find(fieldText(t, "id")); it != facts.questionCounts.end())
                    count += it->second;
        } else if (const auto it = facts.questionCounts.find(taskId); it != facts.questionCounts.end()) {
            count = it->second;
        }
        if (count > 0)
            row.lines.push_back(
                Rich{{std::format("? {} {}", count, count == 1 ? "question" : "questions"), "blocked"}});
    }
    if (task.is_object()) {
        if (anyNeedsOwner && !asks)
            row.lines.push_back(Rich{{"▲ waits for you", "blocked"}});
        if (facts.reports.contains(taskId))
            row.lines.push_back(Rich{{"✓ report sent", "done"}});
        if (const std::string verdict = fieldText(task, "verify_state"); verdict == "failed")
            row.lines.push_back(Rich{{"✕ check failed", "error"}});
        else if (!verdict.empty())
            row.lines.push_back(
                Rich{{std::format("{}/{} goals met", fieldNumber(task, "goals_met"), fieldNumber(task, "goals_total")),
                      verdict == "met" ? "done" : "blocked"}});
    }
    if (!account.empty()) {
        row.varName = "agent_x_account";
        row.varValue = account;
        row.paneDetails = true;
    }
    return row;
}

/// The state of a task as a view says it: "needs you", "asks", or its state.
std::string stateWords(const FleetFacts& facts, const Json& task)
{
    if (fieldFlag(task, "needs_owner") && !facts.questionCounts.contains(fieldText(task, "id")))
        return "needs you";
    if (facts.questionCounts.contains(fieldText(task, "id")))
        return "asks";
    return fieldText(task, "state");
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
/// The task of the active list named @p id, or null.
const Json& taskNamed(const FleetFacts& facts, const std::string& id)
{
    static const Json none;
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks)
            if (fieldText(task, "id") == id)
                return task;
    return none;
}

/// The entry of pr-wait for the pull request @p name ("REPO#N"), or null.
Json pullNamed(const FleetFacts& facts, const std::string& name)
{
    Json found = nullptr;
    forEachPull(facts, [&](const Json& pr) {
        if (found.is_null() && fieldText(pr, "pr") == name)
            found = pr;
    });
    return found;
}

/// "engine-libs#70 merged, 7/7 green": what pr-wait says of a pull request.
std::string pullState(const Json& pr)
{
    const std::string result = fieldText(pr, "result");
    const std::int64_t passed = fieldNumber(pr, "checks_passed");
    const std::int64_t total = fieldNumber(pr, "checks_total");
    const std::string checks = total > 0 && passed == total ? std::format("{}/{} green", passed, total)
                                                            : std::format("{}/{} checks", passed, total);
    return std::format("{} {}, {}", fieldText(pr, "pr"), result.empty() ? std::string("waits") : result, checks);
}

void ownerItems(const FleetFacts& facts, std::vector<Row>& rows)
{
    const Json& items = part(facts.status, "needs");
    if (!items.is_array())
        return;
    for (const auto& item : items) {
        const std::string kind = fieldText(item, "kind");
        const std::string bot = fieldText(item, "bot");
        const std::string task = fieldText(item, "task");
        const std::string name = bot.empty() ? std::string("A bot") : displayName(bot);
        Row row;
        row.state = "blocked";
        if (kind == "question") {
            row.icon = "?";
            row.title = Rich{{name + " asks", {}}, {" · " + joined({task, "task_ask"}, " · "), "muted"}};
            row.lines.push_back(Rich{{cleanText(fieldText(item, "text"), 200), "strong"}});
            std::vector<Row::Action> answers;
            bool broken = false;
            if (const Json& actions = part(item, "actions"); actions.is_array())
                for (const auto& action : actions) {
                    const Json& words = part(action, "argv");
                    std::vector<std::string> argv;
                    if (words.is_array())
                        for (const auto& word : words)
                            if (word.is_string())
                                argv.push_back(word.get<std::string>());
                    if (!argv.empty())
                        argv[0] = facts.program;
                    const bool clean = std::all_of(argv.begin(), argv.end(), [](const std::string& word) {
                        return cleanText(word, 4096) == word;
                    });
                    if (argv.empty() || argv.size() != words.size() || argv.size() > 64 || !clean
                        || cleanText(fieldText(action, "label"), RowLimits::ActionTitle).empty()) {
                        broken = true;
                        continue;
                    }
                    answers.push_back({fieldText(action, "label"), std::move(argv), {}});
                }
            // The answers that fit, then "Other…", which asks for a text: the last of the 4 actions.
            std::vector<std::string> other;
            if (const Json& base = part(item, "answer_argv"); base.is_array())
                for (const auto& word : base)
                    if (word.is_string())
                        other.push_back(word.get<std::string>());
            if (!other.empty())
                other[0] = facts.program;
            // A word that is no text would shift the argv: such a base gives no "Other…", as for the answers.
            const bool canAsk = !other.empty() && other.size() == part(item, "answer_argv").size() && other.size() < 64
                && std::all_of(
                    other.begin(), other.end(),
                    [](const std::string& word) {
                        return cleanText(word, 4096) == word;
                    });
            const std::size_t room = RowLimits::Actions - (canAsk ? 1 : 0);
            if (broken || answers.size() > room)
                row.lines.push_back(std::format("another answer: nocti tasks answer {} --question {} TEXT", task,
                                                fieldNumber(item, "question")));
            for (std::size_t i = 0; i < answers.size() && i < room; ++i)
                row.actions.push_back(std::move(answers[i]));
            if (canAsk)
                row.actions.push_back({"Other…", std::move(other), std::format("Answer of {}", task)});
            row.options = true;
            row.footer = std::format("{} asks, it does not guess.", name);
        } else if (kind == "slot") {
            // The slot watcher keys each notice with the run that holds the slot. A notice with no such key
            // names no run, and is in the Notices tab only.
            const auto key = parseSlotKey(fieldText(item, "key"));
            if (!key)
                continue;
            row.title = fieldText(item, "text");
            row.lines.push_back(joined({"build slot " + std::to_string(key->slot), bot.empty() ? "" : name}, " · "));
            // Free slot while the same run holds the slot. --pid makes run-slot stop nothing when another run took
            // the slot since this read. It also checks the lock, the unit and the pid, and refuses an exclusive run.
            if (const Json& slots = part(facts.status, "slots"); slots.is_array() && !facts.root.empty())
                for (const auto& slot : slots)
                    if (fieldNumber(slot, "slot") == key->slot && fieldNumber(slot, "pid") == key->pid
                        && fieldText(slot, "state") == "held" && !fieldFlag(slot, "exclusive"))
                        row.actions.push_back({"Free slot",
                                               {facts.root + "/workspace/tools/run-slot", "--free",
                                                std::to_string(key->slot), "--pid", std::to_string(key->pid)},
                                               {}});
        } else if (kind == "ask") {
            row.title = Rich{{name + " wants to run", {}}, {task.empty() ? "" : " · " + task, "muted"}};
            Rich review{{"Ask rule: ", "muted"}, {cleanText(fieldText(item, "reason"), 160) + ".", {}}};
            // The state of the pull requests of the task, from pr-wait, and a button for each one that it knows.
            const Json& owner = taskNamed(facts, task);
            if (const Json& prs = part(owner, "prs"); prs.is_array())
                for (const auto& pr : prs) {
                    if (!pr.is_string())
                        continue;
                    const Json wait = pullNamed(facts, pr.get<std::string>());
                    if (wait.is_null())
                        continue;
                    review.spans.push_back({" " + pullState(wait) + ".", "muted"});
                    if (const std::string url = pullUrl(wait); !url.empty() && row.actions.size() < 2)
                        row.actions.push_back({"Show PR", {"xdg-open", url}, {}});
                }
            row.lines.push_back(std::move(review));
            row.footer = "Also in the terminal and on Discord. The first answer counts.";
            row.mergeRequest = true;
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

constexpr std::size_t PanelRows = 32; ///< of one tab of the panel

/// "11m 02s", "40s" or "1h 05m": a time of the panel, to the second below an hour.
std::string clockSpan(std::int64_t seconds)
{
    seconds = std::max<std::int64_t>(0, seconds);
    if (seconds < 60)
        return std::format("{}s", seconds);
    if (seconds < 3600)
        return std::format("{}m {:02}s", seconds / 60, seconds % 60);
    return std::format("{}h {:02}m", seconds / 3600, seconds % 3600 / 60);
}

/// A column of a tab: its title and its width in columns. Width 0 shares the room that the others leave.
struct Column
{
    std::string title;
    int width;
};

/// A cell of a row of the panel: its spans, each with a tone of the package (as the tones of Agent Fleet).
using Cell = std::vector<Span>;

Json cellJson(const Cell& cell)
{
    Json spans = Json::array();
    for (const auto& span : cell)
        if (const std::string text = cleanText(span.text, 200); !text.empty()) {
            Json one = {{"text", text}};
            if (tones().contains(span.tone))
                one["tone"] = span.tone;
            spans.push_back(std::move(one));
        }
    return spans;
}

/// The plain text of a row, for a shell: each cell padded to the width of its column.
std::string cellsText(const std::vector<Cell>& cells, const std::vector<Column>& columns)
{
    std::string out;
    for (std::size_t i = 0; i < cells.size() && i < columns.size(); ++i) {
        std::string text;
        for (const auto& span : cells[i])
            text += span.text;
        text = cleanText(text, 200);
        if (i + 1 < cells.size() && columns[i].width > 0) {
            std::size_t width = 0;
            for (std::size_t at = 0; at < text.size(); ++width)
                nextCharacter(text, at);
            text += std::string(std::size_t(columns[i].width) > width ? std::size_t(columns[i].width) - width : 1, ' ');
        } else if (i + 1 < cells.size()) {
            text += "  ";
        }
        out += text;
    }
    return out;
}

/// A row of a tab: `text` for a shell, `state`, `cells`, and `tone` for the color of the whole row.
Json panelRow(const std::vector<Cell>& cells, const std::vector<Column>& columns, const std::string& state,
              const std::string& tone = {})
{
    Json row = {{"text", cleanText(cellsText(cells, columns), 240)}, {"state", state}, {"cells", Json::array()}};
    for (const auto& cell : cells)
        row["cells"].push_back(cellJson(cell));
    if (tones().contains(tone))
        row["tone"] = tone;
    return row;
}

Json tabJson(const std::string& name, const std::string& count, const std::string& countTone,
             const std::vector<Column>& columns, const std::string& hint, Json rows)
{
    Json heads = Json::array();
    std::vector<Cell> titles;
    for (const auto& column : columns) {
        heads.push_back({{"title", column.title}, {"width", column.width}});
        titles.push_back({{column.title, {}}});
    }
    Json tab = {{"label", count.empty() ? name : name + " " + count},
                {"name", name},
                {"count", count},
                {"header", cellsText(titles, columns)},
                {"columns", std::move(heads)},
                {"hint", cleanText(hint, 120)},
                {"rows", std::move(rows)}};
    if (tones().contains(countTone))
        tab["count_tone"] = countTone;
    return tab;
}

void addPanelRow(Json& rows, Json row)
{
    if (rows.size() < PanelRows)
        rows.push_back(std::move(row));
}

/// "Aster" for the holder of a slot (including "aster: worktree"), "no name" for none.
std::string holderName(const Json& entry)
{
    const std::string holder = fieldText(entry, "holder");
    if (holder.empty())
        return "no name";
    const std::string bot = slotHolderBot(holder);
    return displayName(bot.empty() ? cleanText(holder, 20) : bot);
}

Json slotsTab(const FleetFacts& facts)
{
    const std::vector<Column> columns = {{"SLOT", 6}, {"HELD BY", 10}, {"COMMAND", 0}, {"DIRECTORY", 30}, {"TIME", 9}};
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
                const bool idles = idle >= 360;
                Cell command = {{commandLine(slot, 120), {}}};
                if (fieldFlag(slot, "exclusive"))
                    command.push_back({" · exclusive", "muted"});
                if (idles)
                    command.push_back({std::format(" · idle {}m", idle / 60), "error"});
                row = panelRow({{{std::to_string(number), {}}},
                                {{holderName(slot), {}}},
                                command,
                                {{shortDirectory(fieldText(slot, "cwd")), "muted"}},
                                {{clockSpan(facts.now - fieldNumber(slot, "since")), idles ? "error" : "muted"}}},
                               columns, idles ? "blocked" : "working", idles ? "error" : "");
                // run-slot --free refuses an exclusive run. The panel offers it at once for a slot that idles.
                if (idles && !fieldFlag(slot, "exclusive"))
                    row["button"] = "Free slot";
            } else if (state == "free") {
                row = panelRow({{{std::to_string(number), {}}}, {{"free", "muted"}}}, columns, "idle");
            } else {
                row = panelRow({{{std::to_string(number), {}}}, {{"held with no record", "error"}}}, columns, "error");
            }
            row["slot"] = number;
            addPanelRow(rows, std::move(row));
        }
        if (const Json& waiters = part(facts.status, "waiters"); waiters.is_array())
            for (const auto& waiter : waiters)
                addPanelRow(rows,
                            panelRow({{{"waits", "muted"}},
                                      {{holderName(waiter), {}}},
                                      {{commandLine(waiter, 120), "muted"}},
                                      {{shortDirectory(fieldText(waiter, "cwd")), "muted"}},
                                      {{clockSpan(facts.now - fieldNumber(waiter, "since")), "muted"}}},
                                     columns, "blocked"));
    } else {
        addPanelRow(rows,
                    panelRow({{{"?", {}}},
                              {{"unknown", "error"}},
                              {{"run-slot gave no answer (nocti tasks set work-root DIR)", "error"}}},
                             columns, "error"));
    }
    return tabJson("Slots", slots.is_array() ? std::format("{}/{}", held, slots.size()) : std::string("?"),
                   slots.is_array() && held == std::int64_t(slots.size()) && held > 0 ? "error" : "", columns,
                   "tools/run-slot · 15G cap each · a held slot names its holder", std::move(rows));
}

Json boardTab(const FleetFacts& facts)
{
    const std::vector<Column> columns = {{"TASK", 7},    {"BOT", 9},      {"STATE", 13},
                                         {"REQUEST", 0}, {"QUESTION", 0}, {"REPORT", 12}};
    Json rows = Json::array();
    std::size_t count = 0;
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks) {
            const std::string id = fieldText(task, "id");
            const std::string state = fieldText(task, "state");
            // The Board shows the tasks that a bot has. The open tasks are in the TASKS section of the sidebar.
            if (state == "open")
                continue;
            ++count;
            const std::string words = stateWords(facts, task);
            Span stateSpan{"● " + words, "working"};
            if (words == "needs you")
                stateSpan = {"▲ needs you", "blocked"};
            else if (words == "asks")
                stateSpan = {"? asks", "blocked"};
            else if (words == "review")
                stateSpan = {std::string(ReviewMark) + " review", "violet"};
            const auto question = facts.questions.find(id);
            Span questionSpan{"none", "muted"};
            if (question != facts.questions.end())
                questionSpan = {cleanText(question->second, 160), "blocked"};
            // The report, then the last verifier run: "report sent · 2/2 goals met · nocti did the work".
            Cell reportCell = {facts.reports.contains(id) ? Span{"report sent", "done"} : Span{"none yet", "muted"}};
            if (const std::string verdict = fieldText(task, "verify_state"); !verdict.empty())
                reportCell.push_back({" · " + cleanText(fieldText(task, "verify_line"), 120),
                                      verdict == "met"          ? "done"
                                          : verdict == "failed" ? "error"
                                                                : "blocked"});
            std::vector<Cell> cells = {{{id, {}}},     {{displayName(cleanText(fieldText(task, "bot"), 10)), {}}},
                                       {stateSpan},    {{cleanText(fieldText(task, "request"), 160), {}}},
                                       {questionSpan}, reportCell};
            Json row = panelRow(cells, columns,
                                fieldText(task, "verify_state") == "failed"   ? "error"
                                    : words == "needs you" || words == "asks" ? "blocked"
                                    : words == "review"                       ? "idle"
                                                                              : "working");
            row["task"] = id;
            addPanelRow(rows, std::move(row));
        }
    return tabJson("Board", std::to_string(count), "accent", columns,
                   "each active task: its request, question and report", std::move(rows));
}

Json pullsTab(const FleetFacts& facts)
{
    const std::vector<Column> columns = {{"PR", 20},     {"BOT", 9},   {"TASK", 7},
                                         {"CHECKS", 13}, {"STATE", 0}, {"TIME", 9}};
    Json rows = Json::array();
    std::size_t count = 0;
    const Json& runs = part(facts.status, "pr_waits");
    const bool known = runs.is_array();
    if (known)
        for (const auto& run : runs) {
            const Json& prs = part(run, "prs");
            if (!prs.is_array())
                continue;
            const Json& since = part(run, "since");
            const std::int64_t started = since.is_number() ? std::int64_t(since.get<double>()) : 0;
            for (const auto& pr : prs) {
                if (!pr.is_object())
                    continue;
                ++count;
                const std::string name = fieldText(pr, "pr");
                // The task and the bot of the pull request, from the pull requests of the active tasks.
                std::string task;
                std::string bot;
                if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
                    for (const auto& entry : tasks)
                        if (const Json& its = part(entry, "prs"); its.is_array() && task.empty())
                            for (const auto& one : its)
                                if (one.is_string() && one.get<std::string>() == name) {
                                    task = fieldText(entry, "id");
                                    bot = fieldText(entry, "bot");
                                }
                const std::string result = fieldText(pr, "result");
                const std::int64_t passed = fieldNumber(pr, "checks_passed");
                const std::int64_t total = fieldNumber(pr, "checks_total");
                const bool bad = !result.empty() && result != "merged" && result != "passed" && result != "no-checks";
                Span state{"● checks run", "working"};
                if (result == "merged")
                    state = {"✓ merged", "done"};
                else if (!result.empty() && !bad)
                    state = {"✓ " + cleanText(result, 12), "done"};
                else if (bad)
                    state = {"✕ " + cleanText(result, 12), "error"};
                std::vector<Cell> cells = {
                    {{cleanText(name, 28), "accent"}},
                    {{bot.empty() ? std::string("-") : displayName(bot), {}}},
                    {{task.empty() ? std::string("-") : task, {}}},
                    {{std::format("{}/{} passed", passed, total), total > 0 && passed == total ? "done" : ""}},
                    {state},
                    {{started > 0 ? clockSpan(facts.now - started) : std::string("-"), "muted"}}};
                Json row = panelRow(cells, columns, bad ? "error" : result.empty() ? "working" : "done");
                if (const std::string url = pullUrl(pr); !url.empty()) {
                    row["url"] = url;
                    row["button"] = "Show PR";
                }
                addPanelRow(rows, std::move(row));
            }
        }
    if (!known)
        addPanelRow(
            rows,
            panelRow({{{"unknown", "error"}}, {{"pr-wait gave no answer (nocti tasks set work-root DIR)", "error"}}},
                     columns, "error"));
    return tabJson("PR waits", known ? std::to_string(count) : std::string("?"), "", columns,
                   "tools/pr-wait state files · a file with no lock is ignored", std::move(rows));
}

/// The word and the tone of the kind of a notice in the Notices tab.
std::pair<std::string, std::string> noticeKind(const Json& notice)
{
    const std::string kind = fieldText(notice, "kind");
    if (kind == "slot")
        return fieldText(notice, "text").find("idle") != std::string::npos
            ? std::pair{std::string("idle slot"), std::string("error")}
            : std::pair{std::string("slot"), std::string("blocked")};
    if (kind == "route")
        return {"routing", "violet"};
    if (kind == "check")
        return {"failed check", "error"};
    if (kind == "cooldown")
        return {"cooldown", "muted"};
    if (kind == "usage")
        return {"usage", "blocked"};
    return {cleanText(kind, 14), {}};
}

Json noticesTab(const FleetFacts& facts)
{
    const std::vector<Column> columns = {{"TIME", 8}, {"KIND", 15}, {"NOTICE", 0}};
    Json rows = Json::array();
    if (const Json& all = part(facts.status, "notices"); all.is_array())
        for (const auto& notice : all) {
            if (!notice.is_object())
                continue;
            // A notice of the last 30 minutes has its colors. An older one is gray.
            const bool recent = facts.now - fieldNumber(notice, "created") < 1800;
            const auto [word, tone] = noticeKind(notice);
            Json row = panelRow({{{clockText(fieldNumber(notice, "created")), "muted"}},
                                 {{word, recent ? tone : "muted"}},
                                 {{cleanText(fieldText(notice, "text"), 180), recent ? "" : "muted"}}},
                                columns, fieldText(notice, "kind") == "cooldown" ? "idle" : "blocked");
            if (part(notice, "task").is_string())
                row["task"] = part(notice, "task");
            addPanelRow(rows, std::move(row));
        }
    const std::size_t count = rows.size();
    return tabJson("Notices", std::to_string(count), "", columns, "a new item never takes the focus", std::move(rows));
}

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
    return line + " · " + fieldText(task, "id");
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

namespace {

/// The cells of @p c in a terminal: 0 for a joining mark or a zero-width character, 2 for an East Asian wide
/// character or a pictograph, else 1. A short table that covers the text of a task, not all of Unicode.
int cellsOf(char32_t c)
{
    if ((c >= 0x0300 && c <= 0x036F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x20D0 && c <= 0x20FF)
        || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xFE20 && c <= 0xFE2F) || (c >= 0x200B && c <= 0x200D) || c == 0x2060
        || c == 0xFEFF || (c >= 0xE0100 && c <= 0xE01EF))
        return 0;
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) || (c >= 0x3041 && c <= 0xA4CF)
        || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F)
        || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F)
        || (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD))
        return 2;
    // The emoji of East Asian Width W (Unicode 15) outside the blocks above.
    static constexpr std::pair<char32_t, char32_t> Emoji[] = {
        {0x231A, 0x231B},   {0x23E9, 0x23EC},   {0x23F0, 0x23F0},   {0x23F3, 0x23F3},   {0x25FD, 0x25FE},
        {0x2614, 0x2615},   {0x2648, 0x2653},   {0x267F, 0x267F},   {0x2693, 0x2693},   {0x26A1, 0x26A1},
        {0x26AA, 0x26AB},   {0x26BD, 0x26BE},   {0x26C4, 0x26C5},   {0x26CE, 0x26CE},   {0x26D4, 0x26D4},
        {0x26EA, 0x26EA},   {0x26F2, 0x26F3},   {0x26F5, 0x26F5},   {0x26FA, 0x26FA},   {0x26FD, 0x26FD},
        {0x2705, 0x2705},   {0x270A, 0x270B},   {0x2728, 0x2728},   {0x274C, 0x274C},   {0x274E, 0x274E},
        {0x2753, 0x2755},   {0x2757, 0x2757},   {0x2795, 0x2797},   {0x27B0, 0x27B0},   {0x27BF, 0x27BF},
        {0x2B1B, 0x2B1C},   {0x2B50, 0x2B50},   {0x2B55, 0x2B55},   {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF},
        {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F200, 0x1F251}, {0x1F680, 0x1F6FF}, {0x1F7E0, 0x1F7EB},
        {0x1FA70, 0x1FAFF}};
    for (const auto& [first, last] : Emoji)
        if (c >= first && c <= last)
            return 2;
    return 1;
}

} // namespace

std::vector<TextCell> textCells(const std::string& text)
{
    std::vector<TextCell> out;
    for (std::size_t at = 0; at < text.size();) {
        char32_t c = nextCharacter(text, at);
        if (hidden(c))
            c = ' ';
        TextCell cell;
        appendCharacter(cell.text, c);
        cell.cells = cellsOf(c);
        // VS16 asks for the emoji look, which takes two cells, also of a narrow character.
        if (c == 0xFE0F && !out.empty() && out.back().cells == 1)
            out.back().cells = 2;
        out.push_back(std::move(cell));
    }
    return out;
}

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

Json rowsJson(const std::vector<Row>& rows, const RowsHead& head)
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
        Json out = {{"rows", std::move(list)}};
        if (const std::string subtitle = cleanText(head.subtitle, RowLimits::Subtitle); !subtitle.empty())
            out["subtitle"] = subtitle;
        if (tones().contains(head.tone))
            out["tone"] = head.tone;
        return out;
    };
    std::size_t keep = made.size() > RowLimits::Rows ? RowLimits::Rows - 1 : made.size();
    for (;; --keep) {
        Json out = build(keep);
        // One byte is for the line end that the command prints.
        if (keep == 0 || dumped(out).size() < RowLimits::Bytes)
            return out;
    }
}

std::string rowsText(const std::vector<Row>& rows, const RowsHead& head)
{
    return dumped(rowsJson(rows, head)) + "\n";
}

std::string Rich::plain() const
{
    std::string out;
    for (const auto& span : spans)
        out += span.text;
    return out;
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
                if (!facts.questions.contains(task.name()))
                    facts.questions[task.name()] = question.question;
                ++facts.questionCounts[task.name()];
            }
    }
    for (const auto& setting : listSettings())
        facts.settings[setting.key] = tasks.setting(setting.key);
    facts.usageStop = tasks.usageStop();
    return facts;
}

std::vector<Row> leadRows(const FleetFacts& facts)
{
    std::vector<Row> rows;
    if (const Json& bots = part(facts.status, "bots"); bots.is_array())
        for (const auto& bot : bots)
            if (isRouter(bot))
                rows.push_back(routerCard(facts, bot));
    return rows;
}

std::vector<Row> botRows(const FleetFacts& facts)
{
    std::vector<Row> rows;
    if (const Json& bots = part(facts.status, "bots"); bots.is_array())
        for (const auto& bot : bots)
            if (!isRouter(bot))
                rows.push_back(botCard(facts, bot));
    return rows;
}

RowsHead botsHead(const FleetFacts& facts)
{
    return {std::format("stop at {}%", facts.usageStop), "muted"};
}

std::vector<Row> openTaskRows(const FleetFacts& facts)
{
    std::vector<Row> rows;
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks) {
            if (fieldText(task, "state") != "open")
                continue;
            Row row;
            row.state = "idle";
            row.title = Rich{{joined({fieldText(task, "id"), fieldText(task, "size")}, " "), {}}};
            if (const std::string reason = fieldText(task, "reason"); !reason.empty()) {
                row.title.spans.push_back({" · ", "muted"});
                row.title.spans.push_back({reason, "error"});
            } else if (const std::string bot = fieldText(task, "bot"); !bot.empty()) {
                row.title.spans.push_back({" · waits for " + displayName(bot), "muted"});
            } else {
                row.title.spans.push_back({" · " + cleanText(fieldText(task, "request"), 80), "muted"});
            }
            rows.push_back(std::move(row));
        }
    return rows;
}

RowsHead openTasksHead(const FleetFacts& facts)
{
    const Json& counts = part(facts.status, "counts");
    return {std::format("{} open · {} done today", fieldNumber(counts, "open"), fieldNumber(counts, "done_today")),
            "muted"};
}

namespace {

/// The creation timestamp of the oldest bot/agent mux session in @p facts, or 0 if none.
std::int64_t oldestBotSession(const FleetFacts& facts)
{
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
    return oldest;
}

/// Returns a sanitized pacing object ({level, max_subagents, reason}) for a bot entry.
Json sanitizedPacing(const Json& bot)
{
    const Json& raw = part(bot, "pacing");
    const std::string level = cleanText(fieldText(raw, "level"), 16);
    if (level != "normal" && level != "slow" && level != "pause")
        return {{"level", "normal"}, {"max_subagents", 3}, {"reason", ""}};
    const std::int64_t levelCap = level == "pause" ? 0 : level == "slow" ? 1 : 3;
    std::int64_t maxSubagents = levelCap;
    if (raw.is_object() && raw.contains("max_subagents") && raw["max_subagents"].is_number())
        maxSubagents = std::clamp<std::int64_t>(fieldNumber(raw, "max_subagents"), 0, levelCap);
    const std::string reason = cleanText(fieldText(raw, "reason"), 120);
    return {{"level", level}, {"max_subagents", int(maxSubagents)}, {"reason", reason}};
}

} // namespace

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
        const bool full = !slots.empty() && held == std::int64_t(slots.size());
        slotsRow.title =
            Rich{{"slots ", "muted"}, {std::format("{}/{} held", held, slots.size()), full ? "error" : "muted"}};
        if (waits > 0)
            slotsRow.title.spans.push_back({std::format(" · {} {}", waits, waits == 1 ? "waits" : "wait"), "muted"});
        slotsRow.state = waits > 0 ? "blocked" : held > 0 ? "working" : "idle";
    } else {
        slotsRow.title = Rich{{"slots unknown", "error"}};
        slotsRow.state = "error";
    }
    rows.push_back(std::move(slotsRow));
    // The mux daemon does not tell when it started: the oldest session of a bot stands for it.
    if (const std::int64_t oldest = oldestBotSession(facts); oldest > 0) {
        Row age;
        age.title = Rich{{"● ", "done"}, {std::format("bot sessions up {}", spanText(facts.now - oldest)), "muted"}};
        age.state = "idle";
        rows.push_back(std::move(age));
    }
    return rows;
}

const std::vector<RowSource>& needsSources()
{
    static const std::vector<RowSource> sources = {tasksThatWait, ownerItems, verifierChecks};
    return sources;
}

RowsHead needsHead()
{
    return {"work goes on", {}};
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
                                                          {"text", cleanText(fieldText(task, "request"), 400)},
                                                          {"state", stateWords(facts, task)}};
    out["slots"] = Json::array();
    if (const Json& slots = part(facts.status, "slots"); slots.is_array())
        for (const auto& slot : slots) {
            if (out["slots"].size() == 16)
                break;
            if (!slot.is_object())
                continue;
            const std::string state = fieldText(slot, "state");
            const std::string rawHolder = fieldText(slot, "holder");
            out["slots"].push_back({{"slot", fieldNumber(slot, "slot")},
                                    {"state", cleanText(state, 16)},
                                    {"holder", cleanText(rawHolder, 40)},
                                    {"bot", slotHolderBot(rawHolder)},
                                    {"pid", fieldNumber(slot, "pid")},
                                    {"idle_minutes", state == "held" ? fieldNumber(slot, "idle_seconds") / 60 : 0},
                                    // run-slot --free refuses an exclusive run, and stops nothing without a record.
                                    {"free", state == "held" && !fieldFlag(slot, "exclusive")}});
        }
    const Json& waiters = part(facts.status, "waiters");
    out["waiting"] = waiters.is_array() ? waiters.size() : 0;
    out["waiters"] = Json::array();
    if (waiters.is_array())
        for (const auto& waiter : waiters) {
            if (out["waiters"].size() == 16)
                break;
            if (!waiter.is_object())
                continue;
            const std::string rawHolder = fieldText(waiter, "holder");
            out["waiters"].push_back({{"holder", cleanText(rawHolder, 40)},
                                      {"bot", slotHolderBot(rawHolder)},
                                      {"since", fieldNumber(waiter, "since")}});
        }
    out["settings"] = Json::object();
    for (const auto& setting : listSettings())
        if (setting.values.starts_with("on or off"))
            if (const auto value = facts.settings.find(setting.key); value != facts.settings.end())
                out["settings"][setting.key] = value->second;
    out["tools"] = facts.root.empty() ? Json(nullptr)
                                      : Json{{"run_slot", facts.root + "/workspace/tools/run-slot"},
                                             {"change", facts.root + "/workspace/tools/change"}};
    // Extended summary fields for unified bottom status bar & Fleet Deck.
    out["counts"] = part(facts.status, "counts").is_object() ? part(facts.status, "counts") : Json::object();
    out["usage_stop"] = facts.usageStop;
    out["bots"] = Json::array();
    if (const Json& bots = part(facts.status, "bots"); bots.is_array())
        for (const auto& bot : bots) {
            if (isRouter(bot) || out["bots"].size() >= 32)
                continue;
            const Json& usage = part(bot, "usage");
            const bool lockSession = fieldFlag(bot, "session");
            const std::string live = fieldText(bot, "liveness");
            const bool validLive = livenessStates().contains(live);
            const std::string resolvedLive = validLive
                ? live
                : ((fieldFlag(bot, "ended") || !lockSession) ? std::string("gone") : std::string("quiet"));
            const bool ended = fieldFlag(bot, "ended") || resolvedLive == "gone";
            Json entry = {{"bot", cleanText(fieldText(bot, "bot"), 64)},
                          {"name", cleanText(displayName(fieldText(bot, "bot")), 64)},
                          {"account", cleanText(fieldText(bot, "account"), 64)},
                          {"agent", cleanText(fieldText(bot, "agent"), 32)},
                          {"roles", cleanText(fieldText(bot, "roles"), 128)},
                          {"session", lockSession && !ended},
                          {"liveness", resolvedLive},
                          {"ended", ended},
                          {"owed", fieldNumber(bot, "owed")},
                          {"next_armed", fieldFlag(bot, "next_armed")},
                          {"updated_at", fieldNumber(bot, "updated_at")},
                          {"cooling_down", fieldFlag(bot, "cooling_down")},
                          {"cooldown_until", fieldNumber(bot, "cooldown_until")},
                          {"usage_text", cleanText(usageRich(bot, facts.usageStop).plain(), 128)},
                          {"five_hour", windowUsed(part(usage, "five_hour")).value_or(-1)},
                          {"seven_day", windowUsed(part(usage, "seven_day")).value_or(-1)},
                          {"context", windowUsed(part(usage, "context")).value_or(-1)},
                          {"pacing", sanitizedPacing(bot)},
                          {"tasks", Json::array()}};
            if (const Json& btasks = part(bot, "tasks"); btasks.is_array())
                for (const auto& t : btasks)
                    entry["tasks"].push_back(cleanText(fieldText(t, "id"), 32));
            out["bots"].push_back(std::move(entry));
        }
    out["tasks"] = Json::array();
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks) {
            if (out["tasks"].size() >= 64)
                break;
            const std::string id = cleanText(fieldText(task, "id"), 32);
            const auto q = facts.questions.find(id);
            Json prs = Json::array();
            if (const Json& rawPrs = part(task, "prs"); rawPrs.is_array())
                for (const auto& p : rawPrs)
                    if (p.is_string() && prs.size() < 8)
                        prs.push_back(cleanText(p.get<std::string>(), 100));
            Json entry = {{"id", id},
                          {"request", cleanText(fieldText(task, "request"), 240)},
                          {"state", cleanText(fieldText(task, "state"), 32)},
                          {"state_words", cleanText(stateWords(facts, task), 32)},
                          {"bot", cleanText(fieldText(task, "bot"), 64)},
                          {"umbrella", cleanText(fieldText(task, "umbrella"), 64)},
                          {"directory", cleanText(fieldText(task, "directory"), 512)},
                          {"short_dir", cleanText(shortDirectory(fieldText(task, "directory")), 128)},
                          {"size", cleanText(fieldText(task, "size"), 16)},
                          {"progress", cleanText(fieldText(task, "progress"), 140)},
                          {"reason", cleanText(fieldText(task, "reason"), 140)},
                          {"spawn_state", cleanText(fieldText(task, "spawn_state"), 32)},
                          {"worker_pane", fieldNumber(task, "worker_pane")},
                          {"worker_session", cleanText(fieldText(task, "worker_session"), 64)},
                          {"goals_met", fieldNumber(task, "goals_met")},
                          {"goals_total", fieldNumber(task, "goals_total")},
                          {"needs_owner", fieldFlag(task, "needs_owner")},
                          {"prs", std::move(prs)},
                          {"question", q != facts.questions.end() ? Json(cleanText(q->second, 160)) : Json(nullptr)}};
            out["tasks"].push_back(std::move(entry));
        }
    out["systems"] = Json::array();
    if (const Json& systems = part(facts.status, "systems"); systems.is_array())
        for (const auto& sys : systems) {
            if (out["systems"].size() >= 32)
                break;
            if (!sys.is_object())
                continue;
            Json tags = Json::array();
            if (const Json& rawTags = part(sys, "tags"); rawTags.is_array())
                for (const auto& tag : rawTags)
                    if (tag.is_string() && tags.size() < 16)
                        tags.push_back(cleanText(tag.get<std::string>(), 64));
            out["systems"].push_back({{"name", cleanText(fieldText(sys, "name"), 64)},
                                      {"host", cleanText(fieldText(sys, "host"), 253)},
                                      {"kind", cleanText(fieldText(sys, "kind"), 32)},
                                      {"arch", cleanText(fieldText(sys, "arch"), 64)},
                                      {"gpu", cleanText(fieldText(sys, "gpu"), 128)},
                                      {"slots", fieldNumber(sys, "slots")},
                                      {"tags", std::move(tags)},
                                      {"status", cleanText(fieldText(sys, "status"), 16)},
                                      {"notes", cleanText(fieldText(sys, "notes"), 200)},
                                      {"updated", fieldNumber(sys, "updated")}});
        }
    const std::int64_t oldest = oldestBotSession(facts);
    out["bot_session_age"] = oldest > 0 ? spanText(facts.now - oldest) : std::string();
    return out;
}

Json taskListJson(const std::vector<Task>& tasks, const std::vector<BotRow>& bots, const std::vector<Question>& open,
                  const std::map<std::int64_t, std::pair<int, int>>& goals)
{
    Json out = {{"tasks", Json::array()}, {"bots", Json::array()}};
    // A select dialog of Afterglow takes 500 rows: the newest tasks stay, in the order of the list.
    constexpr std::size_t Most = 500;
    for (std::size_t i = tasks.size() > Most ? tasks.size() - Most : 0; i < tasks.size(); ++i) {
        const Task& task = tasks[i];
        Json prs = Json::array();
        for (const auto& pr : task.prs)
            if (prs.size() < 8)
                prs.push_back(cleanText(pr, 100));
        const Question* question = nullptr;
        for (const auto& one : open)
            if (one.task == task.id) {
                question = &one;
                break;
            }
        // "T-42 needs you · Phee · small · cherry-pick the tray fix to v0.2 · engine-libs#70 · 3/4"
        const std::string state = task.needsOwner && !question ? "needs you" : question ? "asks" : task.state;
        std::vector<std::string> parts = {task.name() + " " + state,
                                          task.bot.empty() ? std::string("no bot") : displayName(task.bot), task.size,
                                          cleanText(task.request, 120), task.reason};
        if (!task.prs.empty())
            parts.push_back(task.prs.front());
        if (const auto counted = goals.find(task.id); counted != goals.end() && counted->second.second > 0)
            parts.push_back(std::format("{}/{}", counted->second.first, counted->second.second));
        Json entry = {{"id", task.name()},
                      {"title", cleanText(joined(parts, " · "), 300)},
                      {"tone",
                       question || task.needsOwner                        ? "blocked"
                           : !task.reason.empty() && task.state == "open" ? "error"
                           : task.state == "open"                         ? "muted"
                           : task.state == "failed"                       ? "error"
                           : task.state == "done"                         ? "done"
                                                                          : ""},
                      {"state", task.state},
                      {"active", task.active()},
                      {"bot", cleanText(task.bot, 64)},
                      // A path is not cut: one that is too long for a view is left out.
                      {"directory", task.directory.size() <= 1024 ? task.directory : std::string()},
                      {"prs", std::move(prs)},
                      {"size", task.size},
                      {"question", nullptr}};
        if (entry["tone"] == "")
            entry.erase("tone");
        if (question)
            entry["question"] = {{"number", question->id}, {"text", cleanText(question->question, 200)}};
        out["tasks"].push_back(std::move(entry));
    }
    for (const auto& bot : bots)
        if (bot.agent != "router")
            out["bots"].push_back(bot.bot);
        else if (!out.contains("router"))
            out["router"] = bot.bot;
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
            // "Phee · claude-2 · free · 5h 41% 1m ago · 7d 88% 1m ago"
            const bool cooling = fieldFlag(bot, "cooling_down");
            std::string title = joined(
                {displayName(fieldText(bot, "bot")),
                 fieldText(bot, "account").empty() ? fieldText(bot, "agent") : fieldText(bot, "account"),
                 locked ? "lock held" : "free", usageRich(bot, facts.usageStop).plain(),
                 cooling ? std::format("cooldown until {}", dayClockText(fieldNumber(bot, "cooldown_until"), facts.now))
                         : std::string()},
                " · ");
            // A bot at the usage stop is red, one at 80% or more yellow, one whose lock is held gray.
            const Json& usage = part(bot, "usage");
            const int used = std::max(windowUsed(part(usage, "five_hour")).value_or(0),
                                      windowUsed(part(usage, "seven_day")).value_or(0));
            const std::string tone = cooling || used >= facts.usageStop ? "error"
                : locked                                                ? "muted"
                : used >= 80                                            ? "blocked"
                                                                        : "";
            Json entry = {{"id", fieldText(bot, "bot")},
                          {"name", displayName(fieldText(bot, "bot"))},
                          {"agent", fieldText(bot, "agent")},
                          {"locked", locked},
                          {"title", cleanText(title, 300)}};
            if (!tone.empty())
                entry["tone"] = tone;
            out["bots"].push_back(std::move(entry));
        }
    if (const Json& tasks = part(facts.status, "tasks"); tasks.is_array())
        for (const auto& task : tasks)
            if (fieldText(task, "state") == "open" && out["tasks"].size() < 200)
                // "T-43 small · the Arch CI job fails on a warning"
                out["tasks"].push_back(
                    {{"id", fieldText(task, "id")},
                     {"bot", fieldText(task, "bot")},
                     {"spawn_state", fieldText(task, "spawn_state")},
                     {"title",
                      cleanText(joined({joined({fieldText(task, "id"), fieldText(task, "size")}, " "),
                                        cleanText(fieldText(task, "request"), 160), fieldText(task, "reason")},
                                       " · "),
                                300)}});
    out["router"] = nullptr;
    if (const Json& bots = part(facts.status, "bots"); bots.is_array())
        for (const auto& bot : bots)
            if (isRouter(bot) && out["router"].is_null())
                out["router"] = displayName(fieldText(bot, "bot"));
    out["usage_stop"] = facts.usageStop;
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

namespace {

bool hasWorkerRole(const std::string& roles)
{
    if (roles.empty())
        return true;
    std::string_view rest = roles;
    while (!rest.empty()) {
        const auto comma = rest.find(',');
        std::string_view role = rest.substr(0, comma);
        while (!role.empty() && role.front() == ' ')
            role.remove_prefix(1);
        while (!role.empty() && role.back() == ' ')
            role.remove_suffix(1);
        if (role == "worker")
            return true;
        if (comma == std::string_view::npos)
            break;
        rest.remove_prefix(comma + 1);
    }
    return false;
}

bool skipForSpawn(const Task& t, std::int64_t now)
{
    if (t.state != "open")
        return true;
    if (t.spawnState == "running" || t.spawnState == "failed" || t.spawnState == "exited")
        return true;
    if (t.spawnState == "spawning" && t.updated > now - TaskList::SpawnLeaseSeconds)
        return true;
    return false;
}

} // namespace

Json dispatchReadyJson(TaskList& list, const FleetFacts& facts, const std::string& root, const LiveInventory* live)
{
    const int expiredLeases = list.expireStaleSpawningLeases(TaskList::SpawnLeaseSeconds);
    LiveInventory effectiveLive = live ? *live : LiveInventory{};
    if (!effectiveLive.sessionsKnown) {
        if (const Json& sessions = part(facts.status, "sessions"); sessions.is_array()) {
            std::set<std::string> parsedSessions;
            bool valid = true;
            for (const auto& entry : sessions) {
                const std::string name = entry.is_object() ? fieldText(entry, "name") : std::string();
                if (name.empty()) {
                    valid = false;
                    break;
                }
                parsedSessions.insert(name);
            }
            if (valid) {
                effectiveLive.sessionsKnown = true;
                effectiveLive.sessions = std::move(parsedSessions);
            }
        }
    }
    const auto reconciled = list.reconcileWorkers(effectiveLive, TaskList::SpawnGraceSeconds);
    Json reconciledIds = Json::array();
    for (const auto& task : reconciled)
        reconciledIds.push_back(task.name());

    const bool autoOn = list.autoSpawn();
    const int maxWorkers = list.maxWorkers();
    const int usageStop = list.usageStop();
    Json out = {{"auto_spawn", autoOn},   {"max_workers", maxWorkers},       {"active_workers", 0},
                {"slots_busy", false},    {"expired_leases", expiredLeases}, {"reconciled", std::move(reconciledIds)},
                {"spawn", Json::array()}, {"skipped", Json::array()}};
    if (!autoOn)
        return out;

    const auto active = list.list("active");
    int activeWorkers = 0;
    std::map<std::string, int> loadByBot;
    std::map<std::string, int> runningByBot;
    for (const auto& t : active) {
        const bool freshLease = t.spawnState == "spawning" && t.updated > facts.now - TaskList::SpawnLeaseSeconds;
        const bool runningWorker = t.spawnState == "running" || freshLease
            || (t.workerPane > 0 && t.spawnState != "failed" && t.spawnState != "exited");
        if (!t.bot.empty() && (t.state != "open" || runningWorker))
            ++loadByBot[t.bot];
        if (!t.bot.empty() && runningWorker)
            ++runningByBot[t.bot];
        if (runningWorker)
            ++activeWorkers;
    }
    out["active_workers"] = activeWorkers;

    // Check build slots (if known and completely full, wait before spawning more workers).
    if (const Json& slots = part(facts.status, "slots"); slots.is_array() && !slots.empty()) {
        std::size_t held = 0;
        for (const auto& slot : slots)
            if (fieldText(slot, "state") != "free")
                ++held;
        if (held >= slots.size()) {
            out["slots_busy"] = true;
            for (const auto& t : active)
                if (!skipForSpawn(t, facts.now)) {
                    list.markSpawnBlocked(t.id, "blocked_slots", "waiting for a free build slot");
                    out["skipped"].push_back({{"task", t.name()}, {"reason", "waiting for a free build slot"}});
                }
            return out;
        }
    }

    // Collect eligible worker bots from status.
    struct Candidate
    {
        std::string bot;
        std::string agent;
        std::string account;
        int load = 0;
        int running = 0;
        Json pacing;
        std::string pacingLevel;
        int leasedThisPass = 0;
    };
    std::vector<Candidate> candidates;
    if (const Json& bots = part(facts.status, "bots"); bots.is_array())
        for (const auto& bot : bots) {
            if (isRouter(bot) || fieldFlag(bot, "cooling_down"))
                continue;
            const std::string agent = fieldText(bot, "agent");
            if (agent != "claude" && agent != "agy")
                continue;
            if (!hasWorkerRole(fieldText(bot, "roles")))
                continue;
            const Json& usage = part(bot, "usage");
            const auto five = windowUsed(part(usage, "five_hour"));
            const auto seven = windowUsed(part(usage, "seven_day"));
            if ((five && *five >= usageStop) || (seven && *seven >= usageStop))
                continue;
            const Json pacing = sanitizedPacing(bot);
            const std::string pacingLevel = fieldText(pacing, "level");
            if (pacingLevel == "pause")
                continue;
            const std::string bid = fieldText(bot, "bot");
            candidates.push_back(
                {bid, agent, fieldText(bot, "account"), loadByBot[bid], runningByBot[bid], pacing, pacingLevel, 0});
        }

    const std::string fallbackRoot = !root.empty() ? root : facts.root;
    for (const auto& t : active) {
        if (skipForSpawn(t, facts.now))
            continue;
        if (activeWorkers >= maxWorkers) {
            out["skipped"].push_back({{"task", t.name()}, {"reason", "max-workers reached"}});
            continue;
        }
        // Expired dispatch-assigned spawning leases may fail over to another eligible candidate.
        const bool canFailover = t.bot.empty()
            || (t.spawnState == "spawning" && t.updated <= facts.now - TaskList::SpawnLeaseSeconds
                && t.dispatchAssigned);
        bool cappedBySlowPacing = false;
        std::vector<std::size_t> order;
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            if (!(canFailover || candidates[i].bot == t.bot))
                continue;
            if (candidates[i].pacingLevel == "slow" && candidates[i].running + candidates[i].leasedThisPass >= 1) {
                cappedBySlowPacing = true;
                continue;
            }
            order.push_back(i);
        }
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            if (candidates[a].load != candidates[b].load)
                return candidates[a].load < candidates[b].load;
            const bool aSlow = candidates[a].pacingLevel == "slow";
            const bool bSlow = candidates[b].pacingLevel == "slow";
            return !aSlow && bSlow;
        });
        if (order.empty()) {
            if (cappedBySlowPacing) {
                out["skipped"].push_back({{"task", t.name()}, {"reason", "pacing slow cap reached"}});
                continue;
            }
            const std::string why = t.bot.empty() ? "no worker bot below quota limit"
                                                  : std::format("{} is unavailable or at quota limit", t.bot);
            list.markSpawnBlocked(t.id, "blocked_quota", why);
            out["skipped"].push_back({{"task", t.name()}, {"reason", why}});
            continue;
        }
        std::string targetDir = t.directory;
        if (targetDir.empty() && !fallbackRoot.empty()) {
            std::error_code ec;
            const std::string ws = fallbackRoot + "/workspace";
            if (std::filesystem::is_directory(ws, ec))
                targetDir = ws;
        }
        const std::string checkRoot = findUmbrella(targetDir).root.empty() ? fallbackRoot : std::string();
        std::map<std::string, DirVerdict> verdictByAgent;
        const Candidate* chosen = nullptr;
        DirVerdict chosenVerdict;
        std::string firstFailure;
        for (const std::size_t idx : order) {
            const Candidate& cand = candidates[idx];
            auto it = verdictByAgent.find(cand.agent);
            if (it == verdictByAgent.end())
                it = verdictByAgent.emplace(cand.agent, checkDirectory(targetDir, cand.agent, checkRoot)).first;
            if (it->second.ok) {
                chosen = &cand;
                chosenVerdict = it->second;
                break;
            }
            if (firstFailure.empty())
                firstFailure = it->second.reason;
        }
        if (!chosen) {
            if (cappedBySlowPacing) {
                out["skipped"].push_back({{"task", t.name()}, {"reason", "pacing slow cap reached"}});
                continue;
            }
            list.markSpawnBlocked(t.id, "failed", firstFailure);
            out["skipped"].push_back({{"task", t.name()}, {"reason", firstFailure}});
            continue;
        }
        const std::string umbrella = !t.umbrella.empty() ? t.umbrella : chosenVerdict.umbrella;
        if (!list.leaseForDispatch(t.id, chosen->bot, umbrella, targetDir, TaskList::SpawnLeaseSeconds, maxWorkers)) {
            out["skipped"].push_back({{"task", t.name()}, {"reason", "already leased or max-workers reached"}});
            continue;
        }
        ++activeWorkers;
        out["active_workers"] = activeWorkers;
        for (auto& cand : candidates)
            if (cand.bot == chosen->bot) {
                ++cand.load;
                ++cand.leasedThisPass;
            }
        out["spawn"].push_back({{"task", t.name()},
                                {"bot", chosen->bot},
                                {"agent", chosen->agent},
                                {"account", chosen->account},
                                {"umbrella", umbrella},
                                {"directory", targetDir},
                                {"size", t.size},
                                {"request", cleanText(t.request, 400)},
                                {"pacing", chosen->pacing}});
    }
    return out;
}

} // namespace Nocti
