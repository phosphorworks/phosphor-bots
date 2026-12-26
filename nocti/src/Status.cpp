// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Status.h"

#include "Needs.h"
#include "Session.h"
#include "SlotWatch.h"
#include "Usage.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <ctime>
#include <format>
#include <sstream>
#include <utility>

#ifdef __linux__
#include "Files.h"

#include <cerrno>
#include <filesystem>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>
#endif

namespace Nocti {

using Json = nlohmann::json;

bool parseLockFile(std::string_view file, unsigned int& majorOut, unsigned int& minorOut, unsigned long long& inodeOut)
{
    const auto first = file.find(':');
    if (first == std::string_view::npos)
        return false;
    const auto second = file.find(':', first + 1);
    if (second == std::string_view::npos)
        return false;
    const auto parse = [](std::string_view part, int base, auto& value) {
        if (part.empty())
            return false;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value, base);
        return error == std::errc() && end == part.data() + part.size();
    };
    return parse(file.substr(0, first), 16, majorOut) && parse(file.substr(first + 1, second - first - 1), 16, minorOut)
        && parse(file.substr(second + 1), 10, inodeOut);
}

std::optional<MountDevice> mountDeviceInInfo(std::string_view mountInfo, std::uint64_t mountId)
{
    std::istringstream lines{std::string(mountInfo)};
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::uint64_t id = 0;
        std::string parentId, dev;
        if (!(words >> id >> parentId >> dev) || id != mountId)
            continue;
        const auto colon = dev.find(':');
        if (colon == std::string::npos)
            return std::nullopt;
        MountDevice result;
        const auto [endMaj, errMaj] = std::from_chars(dev.data(), dev.data() + colon, result.major, 10);
        const auto [endMin, errMin] =
            std::from_chars(dev.data() + colon + 1, dev.data() + dev.size(), result.minor, 10);
        if (errMaj != std::errc() || endMaj != dev.data() + colon || errMin != std::errc()
            || endMin != dev.data() + dev.size())
            return std::nullopt;
        // The optional fields end at a lone "-" token, followed by the filesystem type.
        for (std::string token; words >> token;) {
            if (token == "-") {
                std::string fsType;
                if (words >> fsType)
                    result.stacked = fsType == "overlay" || fsType == "fuse.fuse-overlayfs";
                break;
            }
        }
        return result;
    }
    return std::nullopt;
}

namespace {

#ifdef __linux__
constexpr unsigned long OverlayFsMagic = 0x794c7630UL;

/// The superblock device of @p path from /proc/self/mountinfo, where st_dev differs from the device that
/// /proc/locks prints (for example Btrfs subvolumes and overlayfs mounts).
std::optional<MountDevice> mountDevice(const std::string& path)
{
#ifdef STATX_MNT_ID
    struct statx info{};
    if (::statx(AT_FDCWD, path.c_str(), 0, STATX_MNT_ID, &info) == 0 && (info.stx_mask & STATX_MNT_ID) != 0) {
        if (const auto mountInfo = Bots::readFile("/proc/self/mountinfo"))
            if (auto found = mountDeviceInInfo(*mountInfo, info.stx_mnt_id))
                return found;
    }
#endif
    struct statfs fs{};
    if (::statfs(path.c_str(), &fs) == 0 && static_cast<unsigned long>(fs.f_type) == OverlayFsMagic)
        return MountDevice{0, 0, true};
    return std::nullopt;
}
#endif

} // namespace

bool flockHeld(const std::string& path)
{
#ifdef __linux__
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0)
        return false;
    const auto locks = Bots::readFile("/proc/locks");
    if (!locks)
        return false;
    const unsigned int fileMajor = major(status.st_dev);
    const unsigned int fileMinor = minor(status.st_dev);
    std::optional<MountDevice> superDev;
    bool superDevLoaded = false;
    // "1: FLOCK  ADVISORY  WRITE 1234 00:2b:5678 0 EOF": hex major:minor and decimal inode.
    std::istringstream lines(*locks);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::string number, kind, mode, access, pid, file;
        if (!(words >> number >> kind >> mode >> access >> pid >> file) || kind != "FLOCK")
            continue;
        unsigned int lockMajor = 0;
        unsigned int lockMinor = 0;
        unsigned long long inode = 0;
        if (!parseLockFile(file, lockMajor, lockMinor, inode)
            || inode != static_cast<unsigned long long>(status.st_ino))
            continue;
        // The device of /proc/locks is not st_dev on every file system, so the inode picks the line, and a
        // descriptor of the process that took the lock confirms the file.
        // The process can end while its descriptors are read: every step reports an error and never throws.
        std::error_code failed;
        std::filesystem::directory_iterator entry("/proc/" + pid + "/fd", failed);
        bool fdDenied = false;
        if (!failed) {
            for (std::filesystem::directory_iterator last; !failed && entry != last; entry.increment(failed)) {
                struct stat open{};
                if (::stat(entry->path().c_str(), &open) == 0) {
                    if (open.st_dev == status.st_dev && open.st_ino == status.st_ino)
                        return true;
                } else if (errno == EACCES || errno == EPERM) {
                    fdDenied = true;
                }
            }
            if (!fdDenied)
                continue;
        } else if (failed != std::errc::permission_denied && failed != std::errc::operation_not_permitted) {
            continue;
        }
        // A hardened process (PR_SET_DUMPABLE=0, such as nocti itself) denies /proc/PID/fd (or following its
        // descriptor links when root lacks CAP_SYS_PTRACE) with EACCES or EPERM. Confirm the user from
        // /proc/PID and the device from st_dev or mountinfo (overlayfs locks carry the underlying layer's
        // device, which is not visible inside a container).
        struct stat procStat{};
        if (::stat(("/proc/" + pid).c_str(), &procStat) != 0 || procStat.st_uid != ::geteuid())
            continue;
        if (lockMajor == fileMajor && lockMinor == fileMinor)
            return true;
        if (!superDevLoaded) {
            superDev = mountDevice(path);
            superDevLoaded = true;
        }
        if (superDev && (superDev->stacked || (lockMajor == superDev->major && lockMinor == superDev->minor)))
            return true;
    }
    return false;
#else
    (void)path;
    return false;
#endif
}

std::string clockText(std::int64_t time)
{
    const std::time_t seconds = time;
    std::tm local{};
    ::localtime_r(&seconds, &local);
    return std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
}

std::string dayClockText(std::int64_t time, std::int64_t now)
{
    static constexpr const char* Days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static constexpr const char* Months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                             "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::time_t seconds = time;
    const std::time_t today = now;
    std::tm at{};
    std::tm here{};
    ::localtime_r(&seconds, &at);
    ::localtime_r(&today, &here);
    if (at.tm_year == here.tm_year && at.tm_yday == here.tm_yday)
        return clockText(time);
    // The name of a day is clear only for the 6 days after today.
    if (time > now && time - now < 7 * 86400 && at.tm_wday != here.tm_wday)
        return std::format("{} {}", Days[at.tm_wday], clockText(time));
    return std::format("{} {} {}", at.tm_mday, Months[at.tm_mon], clockText(time));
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

/// "34%" for a usage window, or "unknown".
std::string windowLine(const Json& window)
{
    if (!window.is_object())
        return "unknown";
    const auto used = window.find("used");
    return std::format("{:.0f}%", used != window.end() && used->is_number() ? used->get<double>() : 0.0);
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
    const Json needs = needsOwner(tasks);
    Json slots = nullptr;
    if (!sources.root.empty() && sources.slots)
        slots = jsonOf(sources.run, {sources.root + "/workspace/tools/run-slot", "--status", "--json"});
    Json slotEntries = slots.is_object() && slots.contains("slots") ? slots["slots"] : Json(nullptr);
    int heldSlots = 0;
    int totalSlots = 0;
    if (slotEntries.is_array()) {
        for (auto& entry : slotEntries) {
            if (!entry.is_object())
                continue;
            entry["bot"] = slotHolderBot(text(entry, "holder"));
            ++totalSlots;
            if (text(entry, "state") != "free")
                ++heldSlots;
        }
    }
    Json waiterEntries = slots.is_object() && slots.contains("waiters") ? slots["waiters"] : Json(nullptr);
    if (waiterEntries.is_array())
        for (auto& entry : waiterEntries)
            if (entry.is_object())
                entry["bot"] = slotHolderBot(text(entry, "holder"));

    status["bots"] = Json::array();
    for (const auto& bot : tasks.bots()) {
        Json row = toJson(bot);
        const bool lockHeld =
            !bot.stateDir.empty() && sources.locked && sources.locked(bot.stateDir + "/" + bot.bot + ".lock");
        const bool coolingDown = bot.cooldownUntil > sources.now;
        const Usage usage = bot.stateDir.empty() ? Usage{} : readUsage(usagePath(bot.stateDir));
        row["session"] = lockHeld;
        row["usage"] = toJson(usage, sources.now);
        row["cooling_down"] = coolingDown;
        row["pacing"] = toJson(computePacing(usage, sources.now, coolingDown, heldSlots, totalSlots));
        row["task"] = nullptr;
        row["tasks"] = Json::array();
        // A router: the tasks that it opened today.
        if (bot.agent == "router")
            row["routed_today"] = tasks.countOpenedBy(bot.bot, sources.dayStart);
        bool hasWorkingTask = false;
        bool botNeedsOwner = false;
        for (const auto& task : active)
            if (task.bot == bot.bot && task.state != "open") {
                hasWorkingTask = hasWorkingTask || task.state == "working" || task.state == "claimed";
                botNeedsOwner = botNeedsOwner || task.needsOwner;
                Json card = taskCard(tasks, task);
                if (row["task"].is_null())
                    row["task"] = card;
                row["tasks"].push_back(std::move(card));
            }
        if (needs.is_array())
            for (const auto& item : needs) {
                const std::string kind = text(item, "kind");
                if ((kind == "ask" || kind == "question" || kind == "verify") && text(item, "bot") == bot.bot)
                    botNeedsOwner = true;
            }
        std::optional<SessionState> sessState;
        if (!bot.stateDir.empty())
            sessState = loadSessionState(sessionPath(bot.stateDir));
        BotLivenessInput liveInput;
        liveInput.lockHeld = lockHeld;
        liveInput.hasSessionFile = sessState.has_value();
        if (sessState)
            liveInput.session = *sessState;
        liveInput.hasWorkingTask = hasWorkingTask;
        liveInput.needsOwner = botNeedsOwner;
        liveInput.coolingDown = coolingDown;
        liveInput.isRouter = bot.agent == "router";
        liveInput.now = sources.now;
        const BotLiveness live = classifyBotLiveness(liveInput);
        row["liveness"] = live.state;
        row["ended"] = live.ended;
        row["owed"] = sessState ? sessState->awaited.size() : std::size_t(0);
        row["next_armed"] = sessState ? sessState->nextArmed : false;
        row["updated_at"] = sessState ? sessState->updatedAt : std::int64_t(0);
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
    Json waits = nullptr;
    if (!sources.root.empty() && sources.prWaits)
        waits = jsonOf(sources.run, {sources.root + "/workspace/tools/pr-wait", "--status", "--json"});
    status["slots"] = std::move(slotEntries);
    status["waiters"] = std::move(waiterEntries);
    status["pr_waits"] = waits.is_object() && waits.contains("runs") ? waits["runs"] : Json(nullptr);
    const Json sessions = sources.sessions ? jsonOf(sources.run, {"afterglow", "mux", "ls", "--json"}) : Json(nullptr);
    status["sessions"] = sessions.is_array() ? sessions : Json(nullptr);
    status["systems"] = Json::array();
    for (const auto& sys : tasks.systems())
        status["systems"].push_back(toJson(sys));
    status["notices"] = Json::array();
    for (const auto& notice : tasks.notices(20))
        status["notices"].push_back(toJson(notice));
    status["needs"] = needs;
    return status;
}

std::string statusText(const Json& status, std::int64_t now)
{
    // One block for each subject: a label of 10 columns, then the lines of the block under each other.
    std::string out;
    const auto block = [&out](const char* label, const std::vector<std::string>& lines) {
        for (std::size_t i = 0; i < lines.size(); ++i)
            out += std::format("{:<10}{}\n", i == 0 ? label : "", lines[i]);
    };
    const auto pad = [](std::string text, std::size_t width) {
        std::size_t shown = 0;
        for (const char c : text)
            shown += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
        if (shown < width)
            text.append(width - shown, ' ');
        return text;
    };
    // The bots: a state mark, the name, the task, the state, the account, the usage and its age.
    std::vector<std::string> bots;
    std::size_t nameWidth = 0;
    for (const auto& bot : status["bots"])
        nameWidth = std::max(nameWidth, text(bot, "bot").size());
    const Json needs = status.contains("needs") && status["needs"].is_array() ? status["needs"] : Json::array();
    for (const auto& bot : status["bots"]) {
        const std::string name = pad(text(bot, "bot"), nameWidth);
        if (text(bot, "agent") == "router") {
            const bool live = flag(bot, "session") && !flag(bot, "ended");
            bots.push_back(std::format("◆ {}  {} · {} · {} routed today", name, live ? "running" : "no session",
                                       text(bot, "models").empty() ? "no model" : text(bot, "models"),
                                       number(bot, "routed_today")));
            continue;
        }
        const Json& task = bot["task"];
        const Json& btasks = bot.contains("tasks") && bot["tasks"].is_array() ? bot["tasks"] : Json::array();
        const std::size_t extraTasks = btasks.size() > 1 ? btasks.size() - 1 : 0;
        const std::string primaryId = task.is_object() ? text(task, "id") : std::string("-");
        const std::string taskId = extraTasks > 0 ? std::format("{}+{}", primaryId, extraTasks) : primaryId;
        bool asks = false;
        bool anyNeedsOwner = task.is_object() && flag(task, "needs_owner");
        if (!btasks.empty()) {
            for (const auto& t : btasks) {
                const std::string tid = text(t, "id");
                anyNeedsOwner = anyNeedsOwner || flag(t, "needs_owner");
                for (const auto& item : needs)
                    asks = asks || (text(item, "task") == tid && text(item, "kind") == "question");
            }
        } else {
            for (const auto& item : needs)
                asks = asks || (text(item, "task") == primaryId && text(item, "kind") == "question");
        }
        const bool live = flag(bot, "session") && !flag(bot, "ended");
        std::string state = !live   ? "no session"
            : !task.is_object()     ? "idle"
            : anyNeedsOwner || asks ? "needs you"
                                    : text(task, "state");
        const std::string mark = flag(bot, "cooling_down") ? "✕"
            : state == "needs you"                         ? "▲"
            : state == "no session" || state == "idle"     ? "○"
            : state == "review"                            ? "◔"
                                                           : "●";
        const Json& usage = bot["usage"];
        // An account can give one window only: the age is that of the reading that there is.
        const Json& reading = usage["five_hour"].is_object() ? usage["five_hour"] : usage["seven_day"];
        bots.push_back(
            std::format("{} {}  {}  {}  {}  5h {} · 7d {}  {}", mark, name, pad(taskId, 5), pad(state, 10),
                        pad(text(bot, "account").empty() ? "-" : text(bot, "account"), 8),
                        windowLine(usage["five_hour"]), windowLine(usage["seven_day"]),
                        reading.is_object() ? spanText(number(reading, "age")) + " ago" : std::string("no reading")));
        if (flag(bot, "cooling_down"))
            bots.push_back(std::format("  cooldown until {} ({})", dayClockText(number(bot, "cooldown_until"), now),
                                       text(bot, "cooldown_reason")));
        if (bot.contains("pacing") && bot["pacing"].is_object()) {
            const std::string level = text(bot["pacing"], "level");
            if (level == "pause" || level == "slow") {
                const std::int64_t levelCap = level == "pause" ? 0 : 1;
                const std::int64_t rawMaxSub =
                    bot["pacing"].contains("max_subagents") && bot["pacing"]["max_subagents"].is_number()
                    ? number(bot["pacing"], "max_subagents")
                    : levelCap;
                const int maxSub = int(std::clamp<std::int64_t>(rawMaxSub, 0, levelCap));
                const std::string reason = text(bot["pacing"], "reason");
                std::string note = level == "pause"
                    ? std::string("  pacing pause")
                    : std::format("  pacing {} ({} {})", level, maxSub, maxSub == 1 ? "subagent" : "subagents");
                if (!reason.empty())
                    note += " (" + cutLine(reason, 80) + ")";
                bots.push_back(std::move(note));
            }
        }
    }
    if (bots.empty())
        bots.push_back("none: a bot is in the list after its first session");
    block("bots", bots);
    // The tasks: the counts, then each task that is open and why.
    const Json& counts = status["counts"];
    std::vector<std::string> tasks = {std::format("{} active · {} open · {} done today", number(counts, "active"),
                                                  number(counts, "open"), number(counts, "done_today"))};
    for (const auto& task : status["tasks"])
        if (text(task, "state") == "open")
            tasks.push_back(std::format("{} open · {}{}", text(task, "id"), cutLine(text(task, "request"), 60),
                                        text(task, "reason").empty() ? "" : " [" + text(task, "reason") + "]"));
    block("tasks", tasks);
    // The build slots: each slot on one line, then the runs that wait.
    std::vector<std::string> slots;
    if (!status["slots"].is_array()) {
        slots.push_back("unknown: run-slot gave no answer (set work-root with `nocti tasks set work-root DIR`)");
    } else {
        std::string line;
        for (const auto& slot : status["slots"]) {
            if (!slot.is_object())
                continue;
            const std::string state = text(slot, "state");
            std::string one = std::to_string(number(slot, "slot")) + " ";
            if (state == "held") {
                const std::int64_t idle = number(slot, "idle_seconds");
                one += std::format("{} {}{}{}", text(slot, "holder").empty() ? "no name" : text(slot, "holder"),
                                   spanText(now - number(slot, "since")), flag(slot, "exclusive") ? " exclusive" : "",
                                   idle >= 360 ? std::format(" idle {}m", idle / 60) : "");
            } else {
                one += state == "free" ? "free" : "held with no record";
            }
            line += (line.empty() ? "" : " · ") + one;
        }
        slots.push_back(line.empty() ? std::string("none") : line);
        std::string waits;
        if (status["waiters"].is_array())
            for (const auto& waiter : status["waiters"])
                waits += std::format("{}{} {}", waits.empty() ? "waits: " : " · ",
                                     text(waiter, "holder").empty() ? "no name" : text(waiter, "holder"),
                                     spanText(now - number(waiter, "since")));
        if (!waits.empty())
            slots.push_back(waits);
    }
    block("slots", slots);
    // The pull requests that pr-wait watches.
    std::string pulls;
    if (!status["pr_waits"].is_array()) {
        pulls = "unknown: pr-wait gave no answer";
    } else {
        for (const auto& run : status["pr_waits"]) {
            if (!run.is_object() || !run.contains("prs") || !run["prs"].is_array())
                continue;
            for (const auto& pr : run["prs"]) {
                if (!pr.is_object())
                    continue;
                const std::string result = text(pr, "result");
                pulls += std::format("{}{} {}", pulls.empty() ? "" : " · ", text(pr, "pr"),
                                     result.empty()
                                         ? std::format("{}/{}", number(pr, "checks_passed"), number(pr, "checks_total"))
                                         : result);
            }
        }
        if (pulls.empty())
            pulls = "none";
    }
    block("pr waits", {pulls});
    // The sessions of the mux, and which of them a window shows.
    if (!status["sessions"].is_array()) {
        block("sessions", {"unknown: afterglow gave no answer"});
    } else {
        std::string names;
        std::string shown;
        std::string hidden;
        std::int64_t oldest = 0;
        std::size_t windows = 0;
        for (const auto& session : status["sessions"]) {
            if (!session.is_object())
                continue;
            const std::string name = text(session, "name");
            names += (names.empty() ? "" : ", ") + name;
            const std::int64_t created = number(session, "created");
            if (created > 0 && (oldest == 0 || created < oldest))
                oldest = created;
            if (flag(session, "attached")) {
                ++windows;
                shown += (shown.empty() ? "" : ", ") + name;
            } else {
                hidden += std::format("{}{} {}", hidden.empty() ? "" : " · ", name,
                                      number(session, "used") == created
                                          ? std::string("not shown yet")
                                          : std::format("hidden at {}", clockText(number(session, "used"))));
            }
        }
        block("sessions",
              {names.empty() ? std::string("none")
                             : names + (oldest > 0 ? " · oldest up " + spanText(now - oldest) : "")});
        std::string line = std::to_string(windows);
        if (!shown.empty())
            line += " · shows " + shown;
        if (!hidden.empty())
            line += " · " + hidden;
        block("windows", {line});
    }
    if (status.contains("systems") && status["systems"].is_array() && !status["systems"].empty()) {
        std::vector<std::string> sysLines;
        std::size_t sysWidth = 0;
        for (const auto& sys : status["systems"])
            if (sys.is_object())
                sysWidth = std::max(sysWidth, text(sys, "name").size());
        for (const auto& sys : status["systems"]) {
            if (!sys.is_object())
                continue;
            const std::string st = text(sys, "status");
            const char* mark = st == "online" ? "●" : st == "busy" ? "◔" : "○";
            const std::int64_t slotCount = number(sys, "slots");
            std::string line = std::format("{} {}  {}  {}  {}  {} {}", mark, pad(text(sys, "name"), sysWidth),
                                           pad(text(sys, "kind"), 11), pad(st, 7), text(sys, "host"), slotCount,
                                           slotCount == 1 ? "slot" : "slots");
            if (const std::string arch = text(sys, "arch"); !arch.empty())
                line += " · " + arch;
            if (const std::string gpu = text(sys, "gpu"); !gpu.empty())
                line += " · " + gpu;
            if (const std::string notes = text(sys, "notes"); !notes.empty())
                line += " · " + cutLine(notes, 60);
            sysLines.push_back(std::move(line));
        }
        if (!sysLines.empty())
            block("systems", sysLines);
    }
    // What waits for the owner, and the last notices.
    if (!needs.empty()) {
        std::vector<std::string> lines;
        std::istringstream stream(needsText(needs));
        for (std::string line; std::getline(stream, line);)
            lines.push_back(line);
        block("needs you", lines);
    }
    std::vector<std::string> notices;
    for (const auto& notice : status["notices"]) {
        if (notices.size() == 5)
            break;
        notices.push_back(std::format("{} {}{}: {}", clockText(number(notice, "created")), text(notice, "kind"),
                                      text(notice, "bot").empty() ? "" : " " + text(notice, "bot"),
                                      cutLine(text(notice, "text"), 100)));
    }
    if (notices.empty())
        notices.push_back("none");
    block("notices", notices);
    return out;
}

} // namespace Nocti
