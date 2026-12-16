// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Status.h"

#include "Files.h"
#include "Needs.h"
#include "Usage.h"

#include <charconv>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <format>
#include <sstream>

#include <sys/stat.h>

namespace Nocti {

using Json = nlohmann::json;

bool flockHeld(const std::string& path)
{
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0)
        return false;
    const auto locks = Bots::readFile("/proc/locks");
    if (!locks)
        return false;
    // "1: FLOCK  ADVISORY  WRITE 1234 00:2b:5678 0 EOF": the last part of the sixth word is the inode.
    std::istringstream lines(*locks);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::string number, kind, mode, access, pid, file;
        if (!(words >> number >> kind >> mode >> access >> pid >> file) || kind != "FLOCK")
            continue;
        const auto colon = file.rfind(':');
        if (colon == std::string::npos)
            continue;
        unsigned long long inode = 0;
        const char* first = file.data() + colon + 1;
        const auto [end, error] = std::from_chars(first, file.data() + file.size(), inode);
        if (error != std::errc() || end != file.data() + file.size() || inode != status.st_ino)
            continue;
        // The device of /proc/locks is not st_dev on every file system, so the inode picks the line, and a
        // descriptor of the process that took the lock confirms the file.
        // The process can end while its descriptors are read: every step reports an error and never throws.
        std::error_code failed;
        for (std::filesystem::directory_iterator entry("/proc/" + pid + "/fd", failed), last; !failed && entry != last;
             entry.increment(failed)) {
            struct stat open{};
            if (::stat(entry->path().c_str(), &open) == 0 && open.st_dev == status.st_dev
                && open.st_ino == status.st_ino)
                return true;
        }
    }
    return false;
}

std::string clockText(std::int64_t time)
{
    const std::time_t seconds = time;
    std::tm local{};
    ::localtime_r(&seconds, &local);
    return std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
}

std::string cutLine(const std::string& text, std::size_t length)
{
    std::string line = text;
    for (char& c : line)
        if (static_cast<unsigned char>(c) < 0x20)
            c = ' ';
    if (line.size() <= length)
        return line;
    // Not in the middle of a UTF-8 character.
    std::size_t end = length;
    while (end > 0 && (static_cast<unsigned char>(line[end]) & 0xC0) == 0x80)
        --end;
    return line.substr(0, end) + "…";
}

namespace {

/// The JSON that a command prints, or null.
Json jsonOf(const CommandRunner& run, const std::vector<std::string>& argv)
{
    if (!run)
        return nullptr;
    const auto text = run(argv);
    if (!text)
        return nullptr;
    Json parsed = Json::parse(*text, nullptr, false);
    return parsed.is_discarded() ? Json(nullptr) : parsed;
}

std::string text(const Json& object, const char* key)
{
    if (!object.is_object())
        return {};
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// A whole number of @p object. Another value, and a number that no time or count can be, is 0.
std::int64_t number(const Json& object, const char* key)
{
    if (!object.is_object())
        return 0;
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number())
        return 0;
    const double value = it->get<double>();
    return std::isfinite(value) && std::abs(value) < 1e15 ? std::int64_t(value) : 0;
}

/// True only for a JSON true: the tools of the workspace can give null for a flag.
bool flag(const Json& object, const char* key)
{
    if (!object.is_object())
        return false;
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() && it->get<bool>();
}

std::string commandText(const Json& entry)
{
    std::string out;
    if (!entry.is_object())
        return out;
    if (const auto it = entry.find("command"); it != entry.end() && it->is_array())
        for (const auto& word : *it)
            if (word.is_string())
                out += (out.empty() ? "" : " ") + word.get<std::string>();
    return cutLine(out, 80);
}

std::string windowLine(const Json& window)
{
    if (!window.is_object())
        return "unknown";
    const auto used = window.find("used");
    return std::format("{:.0f}% ({} old)", used != window.end() && used->is_number() ? used->get<double>() : 0.0,
                       spanText(number(window, "age")));
}

} // namespace

std::string fieldText(const Json& object, const char* key)
{
    return text(object, key);
}

std::int64_t fieldNumber(const Json& object, const char* key)
{
    return number(object, key);
}

bool fieldFlag(const Json& object, const char* key)
{
    return flag(object, key);
}

Json gatherStatus(TaskList& tasks, const StatusSources& sources)
{
    Json status;
    const auto active = tasks.list("active");
    status["bots"] = Json::array();
    for (const auto& bot : tasks.bots()) {
        Json row = toJson(bot);
        row["session"] =
            !bot.stateDir.empty() && sources.locked && sources.locked(bot.stateDir + "/" + bot.bot + ".lock");
        row["usage"] = bot.stateDir.empty() ? toJson(Usage{}, sources.now)
                                            : toJson(readUsage(usagePath(bot.stateDir)), sources.now);
        row["cooling_down"] = bot.cooldownUntil > sources.now;
        row["task"] = nullptr;
        for (const auto& task : active)
            if (task.bot == bot.bot && task.state != "open") {
                row["task"] = taskCard(tasks, task);
                break;
            }
        status["bots"].push_back(std::move(row));
    }
    status["tasks"] = Json::array();
    int open = 0;
    for (const auto& task : active) {
        status["tasks"].push_back(taskCard(tasks, task));
        open += task.state == "open";
    }
    status["counts"] = {{"open", open},
                        {"active", active.size()},
                        {"done_today", tasks.list("today", sources.dayStart).size()}};
    Json slots = nullptr;
    Json waits = nullptr;
    if (!sources.root.empty() && sources.slots)
        slots = jsonOf(sources.run, {sources.root + "/workspace/tools/run-slot", "--status", "--json"});
    if (!sources.root.empty() && sources.prWaits)
        waits = jsonOf(sources.run, {sources.root + "/workspace/tools/pr-wait", "--status", "--json"});
    status["slots"] = slots.is_object() && slots.contains("slots") ? slots["slots"] : Json(nullptr);
    status["waiters"] = slots.is_object() && slots.contains("waiters") ? slots["waiters"] : Json(nullptr);
    status["pr_waits"] = waits.is_object() && waits.contains("runs") ? waits["runs"] : Json(nullptr);
    const Json sessions = sources.sessions ? jsonOf(sources.run, {"afterglow", "mux", "ls", "--json"}) : Json(nullptr);
    status["sessions"] = sessions.is_array() ? sessions : Json(nullptr);
    status["notices"] = Json::array();
    for (const auto& notice : tasks.notices(20))
        status["notices"].push_back(toJson(notice));
    status["needs"] = needsOwner(tasks);
    return status;
}

std::string statusText(const Json& status, std::int64_t now)
{
    std::string out = "Bots\n";
    if (status["bots"].empty())
        out += "  none: a bot is in the list after its first session\n";
    for (const auto& bot : status["bots"]) {
        out += std::format(
            "  {}  {}  {}  {}", text(bot, "bot"), text(bot, "account").empty() ? "no account" : text(bot, "account"),
            text(bot, "agent").empty() ? "-" : text(bot, "agent"), flag(bot, "session") ? "session up" : "no session");
        out += std::format("  5h {}  7d {}  context {}\n", windowLine(bot["usage"]["five_hour"]),
                           windowLine(bot["usage"]["seven_day"]), windowLine(bot["usage"]["context"]));
        if (flag(bot, "cooling_down"))
            out += std::format("      cooldown until {} ({})\n", clockText(number(bot, "cooldown_until")),
                               text(bot, "cooldown_reason"));
        if (bot["task"].is_object()) {
            const Json& task = bot["task"];
            out += std::format("      {} {}: {}\n", text(task, "id"), text(task, "state"),
                               cutLine(text(task, "request"), 80));
            out +=
                std::format("      in {}", text(task, "directory").empty() ? "no directory" : text(task, "directory"));
            for (const auto& pr : task["prs"])
                out += "  " + pr.get<std::string>();
            out += "\n";
        }
    }
    const Json& counts = status["counts"];
    out += std::format("Tasks ({} open, {} active, {} done today)\n", number(counts, "open"), number(counts, "active"),
                       number(counts, "done_today"));
    for (const auto& task : status["tasks"]) {
        out += std::format("  {} {}  {}  {}", text(task, "id"), text(task, "state"),
                           text(task, "bot").empty() ? "-" : text(task, "bot"), cutLine(text(task, "request"), 80));
        if (!text(task, "reason").empty())
            out += std::format("  [{}]", text(task, "reason"));
        if (flag(task, "needs_owner"))
            out += "  [waits for the owner]";
        out += "\n";
    }
    out += "Slots\n";
    if (!status["slots"].is_array()) {
        out += "  unknown: run-slot gave no answer (set work-root with `nocti tasks set work-root DIR`)\n";
    } else {
        for (const auto& slot : status["slots"]) {
            const std::string state = text(slot, "state");
            if (state == "held") {
                const std::int64_t idle = number(slot, "idle_seconds");
                out += std::format("  slot {}: {}, {}{}{}: {}\n", number(slot, "slot"),
                                   text(slot, "holder").empty() ? "no name" : text(slot, "holder"),
                                   spanText(now - number(slot, "since")), flag(slot, "exclusive") ? ", exclusive" : "",
                                   idle >= 360 ? std::format(", idle {}m", idle / 60) : "", commandText(slot));
            } else if (state == "free") {
                out += std::format("  slot {}: free\n", number(slot, "slot"));
            } else {
                out += std::format("  slot {}: held with no record\n", number(slot, "slot"));
            }
        }
        if (status["waiters"].is_array())
            for (const auto& waiter : status["waiters"])
                out += std::format("  waits {}: {}: {}\n", spanText(now - number(waiter, "since")),
                                   text(waiter, "holder").empty() ? "no name" : text(waiter, "holder"),
                                   commandText(waiter));
    }
    out += "PR waits\n";
    if (!status["pr_waits"].is_array()) {
        out += "  unknown: pr-wait gave no answer\n";
    } else if (status["pr_waits"].empty()) {
        out += "  none\n";
    } else {
        for (const auto& run : status["pr_waits"]) {
            if (!run.is_object() || !run.contains("prs") || !run["prs"].is_array())
                continue;
            for (const auto& pr : run["prs"])
                out += std::format("  {}: {}, {}/{} checks passed{}\n", text(pr, "pr"),
                                   text(pr, "result").empty() ? "waiting" : text(pr, "result"),
                                   number(pr, "checks_passed"), number(pr, "checks_total"),
                                   flag(pr, "waits_for_merge") ? ", merges when green" : "");
        }
    }
    out += "Sessions\n";
    if (!status["sessions"].is_array()) {
        out += "  unknown: afterglow gave no answer\n";
    } else if (status["sessions"].empty()) {
        out += "  none\n";
    } else {
        for (const auto& session : status["sessions"]) {
            if (!session.is_object())
                continue;
            out += std::format("  {}: {}, {} tabs, {} panes, created {} ago\n", text(session, "name"),
                               flag(session, "attached") ? std::string("a window shows it")
                                   : number(session, "used") == number(session, "created")
                                   ? std::string("no window showed it yet")
                                   : std::format("window closed at {}", clockText(number(session, "used"))),
                               number(session, "tabs"), number(session, "panes"),
                               spanText(now - number(session, "created")));
        }
    }
    if (status.contains("needs") && status["needs"].is_array() && !status["needs"].empty()) {
        out += "Needs you\n";
        std::istringstream lines(needsText(status["needs"]));
        for (std::string line; std::getline(lines, line);)
            out += "  " + line + "\n";
    }
    out += "Notices\n";
    if (status["notices"].empty())
        out += "  none\n";
    for (const auto& notice : status["notices"])
        out += std::format("  {} {}{}: {}\n", clockText(number(notice, "created")), text(notice, "kind"),
                           text(notice, "bot").empty() ? "" : " " + text(notice, "bot"),
                           cutLine(text(notice, "text"), 100));
    return out;
}

} // namespace Nocti
