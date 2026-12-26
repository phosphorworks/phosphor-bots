// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Cli.h"

#include "AskRules.h"
#include "Config.h"
#include "DirCheck.h"
#include "Files.h"
#include "Mailbox.h"
#include "Needs.h"
#include "Preharness.h"
#include "Route.h"
#include "Rows.h"
#include "Session.h"
#include "Status.h"
#include "Tasks.h"
#include "Time.h"
#include "Usage.h"
#include "Verifier.h"
#include "Version.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>

namespace Nocti {

using Json = nlohmann::json;

namespace {

/// A wrong command line: said on the error output, with the exit status 2.
struct UsageError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

/// --help or -h among the options of a mode: the mode prints its usage and does nothing else. It is no
/// std::exception, so that no handler inside a mode takes it for a failure.
struct HelpWanted
{
};

/// The usage of each command mode but `route` (Route.cpp), for --help.
const std::map<std::string, std::string>& modeUsages()
{
    static const std::map<std::string, std::string> usages = {
        {"tasks",
         "usage: nocti tasks [list [--all|--active|--today]]\n"
         "       nocti tasks show T-N [--width N] [--color]\n"
         "       nocti tasks add [--dir DIR] [--umbrella NAME] [--bot BOT] [--big|--small] [--verify] REQUEST...\n"
         "       nocti tasks worker T-N [--pane ID] [--session NAME] [--state STATE] [--reason TEXT]\n"
         "       nocti tasks worker T-N --release [--bot ID] [--state pending|failed] [--reason TEXT]\n"
         "       nocti tasks worker --pane ID --state exited [--reason TEXT]\n"
         "       nocti tasks route T-N big|small\n"
         "       nocti tasks give T-N BOT\n"
         "       nocti tasks cancel T-N\n"
         "       nocti tasks answer T-N [--question N] TEXT...\n"
         "       nocti tasks needs\n"
         "       nocti tasks goal T-N TEXT...\n"
         "       nocti tasks verify T-N [on|off]\n"
         "       nocti tasks set [KEY [VALUE]]\n"
         "Each form also takes --json, --db FILE and --root DIR before its text.\n"
         "A text that starts with - goes after --.\n"},
        {"status", "usage: nocti status [--json] [--root DIR] [--db FILE]\n"},
        {"fleet",
         "usage: nocti fleet lead|bots|open-tasks|topbar|needs [--root DIR] [--db FILE]\n"
         "       nocti fleet panel|spawn [--root DIR] [--db FILE]\n"
         "       nocti fleet dispatch-ready [--live-panes LIST] [--live-sessions LIST] [--root DIR] [--db FILE]\n"
         "       nocti fleet tasks [--all|--active|--today|--id T-N] [--root DIR] [--db FILE]\n"
         "Each form prints JSON for Agent Fleet of Afterglow.\n"},
        {"check", "usage: nocti check DIR claude|agy [--root ROOT] [--bot ID [--db FILE]] [--json] [--color]\n"},
        {"config", "usage: nocti config ID [--rules FILE] [--db FILE] [--color]\n"},
        {"ask-hook",
         "usage: nocti ask-hook [--rules FILE] [--bot ID] [--db FILE]\n"
         "The hook reads the call on the standard input.\n"},
        {"--hook",
         "usage: nocti --hook [--bot ID] [--event EVENT] [--state DIR]\n"
         "The hook reads the Antigravity hook JSON on the standard input and prints the decision.\n"},
        {"usage",
         "usage: nocti usage record --bot ID [--agy] [--state DIR] [--db FILE]\n"
         "       nocti usage show --bot ID [--state DIR] [--db FILE] [--json]\n"
         "record reads the status line JSON on the standard input.\n"},
        {"cooldown", "usage: nocti cooldown --bot ID [--clear] [--seconds N] [--state DIR] [--db FILE]\n"},
        {"mail",
         "usage: nocti mail send --from BOT --to BOT [--kind KIND] [--task T-N] [--ipc-dir DIR] [--json] [--] TEXT...\n"
         "       nocti mail read --bot BOT [--after SEQ | --unread] [--ack SEQ] [--limit N] [--ipc-dir DIR] [--json]\n"
         "       nocti mail peers [--ipc-dir DIR] [--json]\n"
         "       nocti mail register --bot BOT [--pid PID] [--task T-N] [--cwd DIR] [--ipc-dir DIR] [--json]\n"},
        {"systems",
         "usage: nocti systems [list [--kind TYPE] [--json] [--db FILE]]\n"
         "       nocti systems add NAME --host HOST --kind TYPE [--arch ARCH] [--gpu GPU] [--slots N] [--tag TAG] "
         "[--tags LIST] [--status STATUS] [--notes TEXT] [--db FILE] [--json]\n"
         "       nocti systems status NAME online|offline|busy [--notes TEXT] [--db FILE] [--json]\n"
         "       nocti systems remove NAME [--db FILE] [--json]\n"},
        {"preharness",
         "usage: nocti preharness test [FILE] [--json]\n"
         "Validates and self-tests the built-in pre-harness rules, or a JSON rule file.\n"},
    };
    return usages;
}

/// The arguments of a mode: its options (those of @p valued take the next word as their value) and its words.
struct Arguments
{
    std::map<std::string, std::string> options;
    std::map<std::string, std::vector<std::string>> multi;
    std::vector<std::string> words;

    /// @p textFrom: for a verb in it, the count of words after which every argument is a word of the text
    /// (`add` takes its request, `answer` its answer), so that "--json" in a request stays in the request.
    Arguments(const std::vector<std::string>& args, std::size_t from, const std::set<std::string>& flags,
              const std::set<std::string>& valued, const std::map<std::string, std::size_t>& textFrom = {})
    {
        bool onlyWords = false;
        for (std::size_t i = from; i < args.size(); ++i) {
            const std::string& argument = args[i];
            if (!words.empty())
                if (const auto text = textFrom.find(words[0]); text != textFrom.end() && words.size() >= text->second)
                    onlyWords = true;
            if (!onlyWords && (argument == "--help" || argument == "-h"))
                throw HelpWanted();
            if (onlyWords || !argument.starts_with("--")) {
                words.push_back(argument);
            } else if (argument == "--") {
                onlyWords = true;
            } else if (flags.contains(argument)) {
                options[argument] = "1";
            } else if (valued.contains(argument)) {
                if (i + 1 >= args.size())
                    throw UsageError(std::format("{} needs a value", argument));
                const std::string& val = args[++i];
                options[argument] = val;
                multi[argument].push_back(val);
            } else {
                throw UsageError(std::format("{} is no option here", argument));
            }
        }
    }
    bool has(const std::string& option) const
    {
        return options.contains(option);
    }
    std::string value(const std::string& option) const
    {
        const auto it = options.find(option);
        return it == options.end() ? std::string() : it->second;
    }
    std::vector<std::string> values(const std::string& option) const
    {
        const auto it = multi.find(option);
        return it == multi.end() ? std::vector<std::string>{} : it->second;
    }
};

std::string joined(const std::vector<std::string>& words, std::size_t from)
{
    std::string out;
    for (std::size_t i = from; i < words.size(); ++i)
        out += (i > from ? " " : "") + words[i];
    return out;
}

std::int64_t taskId(const Arguments& arguments, std::size_t word)
{
    if (arguments.words.size() <= word)
        throw UsageError("the id of a task is needed, such as T-41");
    const auto id = parseTaskName(arguments.words[word]);
    if (!id)
        throw UsageError(std::format("\"{}\" is no id of a task (T-41)", arguments.words[word]));
    return *id;
}

std::int64_t startOfDay(std::int64_t now)
{
    const std::time_t seconds = now;
    std::tm local{};
    ::localtime_r(&seconds, &local);
    local.tm_hour = local.tm_min = local.tm_sec = 0;
    return std::mktime(&local);
}

/// "T-41 working · nocti · check the OBS rebuild of 3.6.2".
std::string taskLine(const Task& task)
{
    std::string line = std::format("{} {} · {} · {}", task.name(), task.state, task.bot.empty() ? "no bot" : task.bot,
                                   cutLine(task.request, 100));
    if (!task.reason.empty())
        line += std::format(" [{}]", task.reason);
    if (task.needsOwner)
        line += " [waits for the owner]";
    return line;
}

Json fullTask(TaskList& list, const Task& task)
{
    Json out = taskCard(list, task);
    out["goals"] = Json::array();
    for (const auto& goal : list.goals(task.id))
        out["goals"].push_back(toJson(goal));
    out["questions"] = Json::array();
    for (const auto& question : list.questions(task.id))
        out["questions"].push_back(toJson(question));
    const auto report = list.report(task.id);
    out["report"] = report ? Json(report->text) : Json(nullptr);
    out["events"] = Json::array();
    for (const auto& event : list.events(task.id))
        out["events"].push_back({{"at", event.at}, {"bot", event.bot}, {"kind", event.kind}, {"detail", event.detail}});
    return out;
}

/// How a text of the command line looks: the width of the terminal in cells (0: unknown), and whether it has
/// colors (the SGR sequences of a terminal, which `less -R` shows).
struct Look
{
    std::size_t width = 0;
    bool color = false;
};

/// The SGR parameters of the tones of a text.
constexpr const char* Muted = "90";
constexpr const char* Strong = "1";
constexpr const char* Accent = "36";
constexpr const char* Blocked = "33";
constexpr const char* Bad = "31";
constexpr const char* Good = "32";

/// A part of a line in one look: the SGR parameters of a tone, or none.
struct Part
{
    std::string text;
    std::string sgr;
};

/// A line of parts. A line that a column wraps goes on under its cell @c hang.
struct Line
{
    std::vector<Part> parts;
    std::size_t hang = 0;
};

/// One part: with colors, in its tone and with each control character a space, so that a text of a task
/// cannot send a sequence of its own to the terminal. Without colors, as it is.
std::string partText(const std::string& text, const std::string& sgr, bool color)
{
    if (!color)
        return text;
    std::string clean;
    for (const auto& cell : textCells(text))
        clean += cell.text;
    return sgr.empty() || clean.empty() ? clean : std::format("\x1b[{}m{}\x1b[0m", sgr, clean);
}

/// @p line on one line, as long as it is.
std::string lineText(const Line& line, bool color)
{
    std::string out;
    for (const auto& part : line.parts)
        out += partText(part.text, part.sgr, color);
    return out;
}

/// A line of a column: its text and its cells.
struct ColumnLine
{
    std::string text;
    std::size_t cells = 0;
};

/// @p line in lines of @p width cells at most: cut after a word where one fits, else inside the word. The lines
/// after the first start at the cell of its hang, when the column has room for 8 cells after it.
std::vector<ColumnLine> wrapLine(const Line& line, std::size_t width, bool color)
{
    struct Glyph
    {
        std::string text;
        std::size_t cells;
        std::size_t part;
    };
    std::vector<Glyph> glyphs;
    for (std::size_t p = 0; p < line.parts.size(); ++p)
        for (auto& cell : textCells(line.parts[p].text))
            glyphs.push_back({std::move(cell.text), std::size_t(cell.cells), p});
    const std::size_t hang = width >= line.hang + 8 ? line.hang : 0;
    std::vector<ColumnLine> out;
    std::size_t at = 0;
    bool first = true;
    do {
        const std::size_t room = first ? width : width - hang;
        std::size_t end = at;
        std::size_t used = 0;
        std::size_t space = std::string::npos; ///< the last space after a word, where the line can end
        while (end < glyphs.size() && used + glyphs[end].cells <= room) {
            // In the first line, the spaces of the label are no place to cut.
            if (glyphs[end].text == " " && end > at && used > (first ? hang : 0) && glyphs[end - 1].text != " ")
                space = end;
            used += glyphs[end].cells;
            ++end;
        }
        if (end < glyphs.size() && glyphs[end].text == " " && end > at)
            space = end;
        std::size_t cut = end < glyphs.size() && space != std::string::npos ? space : end;
        if (cut == at && at < glyphs.size())
            cut = at + 1; // a character wider than the room
        std::size_t last = cut;
        while (last > at && glyphs[last - 1].text == " ")
            --last;
        ColumnLine made;
        if (!first) {
            made.text = std::string(hang, ' ');
            made.cells = hang;
        }
        for (std::size_t i = at; i < last;) {
            const std::size_t part = glyphs[i].part;
            std::string run;
            for (; i < last && glyphs[i].part == part; ++i) {
                run += glyphs[i].text;
                made.cells += glyphs[i].cells;
            }
            made.text += color && !line.parts[part].sgr.empty()
                ? std::format("\x1b[{}m{}\x1b[0m", line.parts[part].sgr, run)
                : run;
        }
        out.push_back(std::move(made));
        at = cut;
        while (at < glyphs.size() && glyphs[at].text == " ")
            ++at;
        first = false;
    } while (at < glyphs.size());
    return out;
}

/// The narrowest terminal in which `tasks show` puts the goals beside the fields.
constexpr std::size_t TwoColumns = 88;
/// The cells between the two columns.
constexpr std::size_t ColumnGap = 4;

/// @p left and @p right as a text: beside each other when the width has room for two columns, else one after
/// the other, as they are.
std::string columnsText(const std::vector<Line>& left, const std::vector<Line>& right, const Look& look)
{
    std::string out;
    if (look.width < TwoColumns) {
        // One column: no wider than the width when there is one, so that a pager of that width shows each line
        // on one row.
        for (const auto* lines : {&left, &right})
            for (const auto& line : *lines) {
                if (line.parts.empty())
                    continue;
                if (look.width == 0) {
                    out += lineText(line, look.color) + "\n";
                    continue;
                }
                for (const auto& made : wrapLine(line, look.width, look.color))
                    out += made.text + "\n";
            }
        return out;
    }
    const auto wrapped = [&look](const std::vector<Line>& lines, std::size_t width) {
        std::vector<ColumnLine> all;
        for (const auto& line : lines)
            for (auto& made : wrapLine(line, width, look.color))
                all.push_back(std::move(made));
        return all;
    };
    if (right.empty()) {
        for (const auto& line : wrapped(left, look.width))
            out += line.text + "\n";
        return out;
    }
    const std::size_t leftWidth = (look.width - ColumnGap) / 2;
    const auto one = wrapped(left, leftWidth);
    const auto two = wrapped(right, look.width - ColumnGap - leftWidth);
    for (std::size_t i = 0; i < std::max(one.size(), two.size()); ++i) {
        std::string line = i < one.size() ? one[i].text : std::string();
        if (i < two.size() && !two[i].text.empty())
            line += std::string(leftWidth - (i < one.size() ? one[i].cells : 0) + ColumnGap, ' ') + two[i].text;
        out += line + "\n";
    }
    return out;
}

/// The tone of the state of a task.
std::string stateSgr(const std::string& state, bool waits)
{
    if (waits)
        return Blocked;
    if (state == "done")
        return Good;
    if (state == "failed")
        return Bad;
    if (state == "open")
        return Muted;
    return Accent;
}

/// The tone of the verdict of a goal.
std::string verdictSgr(const std::string& verdict)
{
    return verdict == "met" ? Good : verdict == "not met" ? Bad : Muted;
}

/// The text of `tasks show`: one field on each line, its label in a column of 11, the lines of a long value
/// under each other. @p pulls is what pr-wait says (`--status --json`), or null. @p verifier says which account
/// the next verifier run uses, for a task that opted in. In a terminal of TwoColumns cells or more, the goals
/// stand beside the fields.
std::string taskText(const Json& task, const Json& pulls, const std::string& verifier, const Look& look)
{
    const bool two = look.width >= TwoColumns;
    std::vector<Line> left;
    std::vector<Line> right;
    const auto field = [](std::vector<Line>& into, const std::string& label, const std::string& value,
                          const std::string& sgr = {}) {
        std::size_t start = 0;
        bool first = true;
        // A value of more lines keeps its lines, each under the first.
        do {
            const std::size_t end = value.find('\n', start);
            const std::string line = value.substr(start, end == std::string::npos ? std::string::npos : end - start);
            into.push_back({{{std::format("{:<11}", first ? label : ""), Muted}, {line, sgr}}, 11});
            first = false;
            start = end == std::string::npos ? value.size() + 1 : end + 1;
        } while (start <= value.size());
    };
    const auto text = [&task](const char* key) {
        return task.contains(key) && task[key].is_string() ? task[key].get<std::string>() : std::string();
    };
    const bool waits =
        task.contains("needs_owner") && task["needs_owner"].is_boolean() && task["needs_owner"].get<bool>();
    left.push_back({{{std::format("{:<11}", "task"), Muted},
                     {text("id"), Strong},
                     {"  ", {}},
                     {text("state"), stateSgr(text("state"), waits)}},
                    11});
    field(left, "request", text("request"));
    std::string route = text("size").empty() ? std::string("not decided") : text("size");
    if (!text("route_step").empty()) {
        route += " · the " + text("route_step");
        if (task["route_probability"].is_number())
            route += std::format(", p {:.2f}", task["route_probability"].get<double>());
    }
    field(left, "route", route);
    if (!text("bot").empty())
        field(left, "bot", text("bot") + (text("account").empty() ? "" : " · " + text("account")));
    field(left, "directory", text("directory").empty() ? std::string("none") : text("directory"));
    for (const auto& pr : task["prs"]) {
        std::string line = pr.get<std::string>();
        // The checks of the pull request, when pr-wait watches it.
        // pr-wait writes these keys. A const operator[] on a missing key is undefined, so each read checks first.
        if (pulls.is_object() && pulls.contains("runs") && pulls.at("runs").is_array())
            for (const auto& run : pulls.at("runs"))
                if (run.is_object() && run.contains("prs") && run.at("prs").is_array())
                    for (const auto& entry : run.at("prs"))
                        if (entry.is_object() && fieldText(entry, "pr") == line) {
                            const std::string result = fieldText(entry, "result");
                            line += result.empty()
                                ? std::format(" · pr-wait {}/{} checks", fieldNumber(entry, "checks_passed"),
                                              fieldNumber(entry, "checks_total"))
                                : " · pr-wait: " + cleanText(result, 40);
                        }
        field(left, "pr", line);
    }
    const int total = int(task["goals"].size());
    int met = 0;
    for (const auto& goal : task["goals"])
        met += goal["verdict"] == "met";
    std::string progress = total > 0 ? std::format("{}/{}", met, total) : std::string();
    if (!text("progress").empty())
        progress += (progress.empty() ? "" : " · ") + std::string("on: ") + text("progress");
    if (!progress.empty())
        field(left, "progress", progress);
    if (!text("reason").empty())
        field(left, "reason", text("reason"), Bad);
    bool asked = false;
    for (const auto& question : task["questions"]) {
        asked = true;
        std::string line = question["question"].get<std::string>();
        for (const auto& option : question["options"])
            line += "\n- " + option.get<std::string>();
        line += "\nanswer: "
            + (question["answer"].is_string() ? question["answer"].get<std::string>() : std::string("none yet"));
        field(left, "question", line);
    }
    if (!asked)
        field(left, "question", "none");
    field(left, "report", task["report"].is_string() ? task["report"].get<std::string>() : std::string("none yet"));
    if (!task["events"].empty()) {
        // An empty line has no parts: one column leaves it out.
        if (two)
            left.push_back({});
        left.push_back({{{"events", Muted}}, 0});
        for (const auto& event : task["events"])
            left.push_back(
                {{{std::format(
                       "  {}  {}{}{}", clockText(event["at"].get<std::int64_t>()), event["kind"].get<std::string>(),
                       event["bot"].get<std::string>().empty() ? "" : " by " + event["bot"].get<std::string>(),
                       event["detail"].get<std::string>().empty() ? "" : ": " + event["detail"].get<std::string>()),
                   Muted}},
                 9});
    }
    const bool verify = task["verify"].get<bool>();
    if (total > 0 || verify || !text("verify_state").empty()) {
        std::string head = std::format("verifier: {} for this task", verify ? "on" : "off");
        if (!text("verify_line").empty()) {
            head += "\n" + text("verify_line");
            if (!text("verify_bot").empty())
                head += ", checked on the account of " + text("verify_bot");
            head += " at " + clockText(task["verify_at"].get<std::int64_t>());
        }
        if (verify && !verifier.empty())
            head += "\n" + verifier;
        field(right, "goals", head, Muted);
        if (two && total > 0)
            right.push_back({});
        for (const auto& goal : task["goals"]) {
            const std::string verdict = goal["verdict"].get<std::string>();
            const std::string note = goal["note"].get<std::string>();
            const std::string shown = verdict.empty() ? "open" : verdict;
            right.push_back({{{"  ", {}},
                              {std::format("{:<9}", shown), verdictSgr(shown)},
                              {goal["text"].get<std::string>() + (note.empty() ? "" : ": " + note), {}}},
                             11});
        }
        if (verify) {
            if (two)
                right.push_back({});
            right.push_back(
                {{{"Read-only tools: Read, Grep, Glob, with git log, git diff, gh view and list run before.", Muted}},
                 0});
            right.push_back({{{"Three \"not met\" in a row go to Needs you.", Muted}}, 0});
        }
        if (const int streak = task["not_met_streak"].get<int>(); streak > 0)
            right.push_back(
                {{{std::format("{} {} in a row with a goal not met.", streak, streak == 1 ? "run" : "runs"), Bad}}, 0});
    }
    return columnsText(left, right, look);
}

/// The width of `--width N`: a whole number of cells, 20-1000. No option is no width.
std::size_t widthOf(const Arguments& arguments)
{
    if (!arguments.has("--width"))
        return 0;
    const std::string text = arguments.value("--width");
    std::size_t width = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), width);
    if (error != std::errc() || end != text.data() + text.size() || width < 20 || width > 1000)
        throw UsageError("--width is a number of cells from 20 to 1000");
    return width;
}

std::string dbPath(const Arguments& arguments)
{
    return arguments.has("--db") ? arguments.value("--db") : defaultTasksPath();
}

std::string stateDirOf(const Arguments& arguments, const std::string& bot)
{
    // --state names the folder that holds the state folders of the bots, as XDG_STATE_HOME does.
    if (arguments.has("--state"))
        return arguments.value("--state") + "/" + bot;
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    if (state && *state)
        return std::string(state) + "/" + bot;
    if (!home || !*home)
        throw UsageError("HOME is not set: name the state folder with --state");
    return std::string(home) + "/.local/state/" + bot;
}

std::string botOf(const Arguments& arguments)
{
    const std::string bot = arguments.value("--bot");
    if (!validBot(bot))
        throw UsageError("--bot ID is needed: 1 to 32 lowercase letters, digits and dashes");
    return bot;
}

std::string readAll(std::istream& in)
{
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void tellFleet(const CliEnv& env)
{
    // Agent Fleet shows the list: tell it to read the list again. No window is no error. The command waits
    // for aglow (5 seconds at most), so that its end is not the end of aglow too.
    if (env.run && env.fleetRefresh.value_or(true))
        env.run({"aglow", "run", "agent-fleet", "refresh"});
}

StatusSources sourcesOf(const Arguments& arguments, TaskList& list, const CliEnv& env, std::int64_t now);

int tasksMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env, std::int64_t now)
{
    // The options of `add`, `answer` and `goal` stand before the text: after its first word, all is text.
    const Arguments arguments(
        args, 1, {"--json", "--all", "--active", "--today", "--big", "--small", "--verify", "--color", "--release"},
        {"--db", "--dir", "--umbrella", "--bot", "--question", "--root", "--width", "--pane", "--session", "--state",
         "--reason"},
        {{"add", 2}, {"answer", 3}, {"goal", 3}});
    const bool json = arguments.has("--json");
    const std::string verb = arguments.words.empty() ? "list" : arguments.words[0];
    static const std::set<std::string> verbs = {"list",   "show",   "add", "worker", "route", "give",
                                                "cancel", "answer", "set", "needs",  "goal",  "verify"};
    if (!verbs.contains(verb))
        throw UsageError(std::format(
            "\"{}\" is not list, show, add, worker, route, give, cancel, answer, set, needs, goal or verify", verb));
    if (arguments.has("--question") && verb != "answer")
        throw UsageError("--question is an option of answer");
    if (arguments.has("--umbrella") && verb != "add")
        throw UsageError("--umbrella is an option of add");
    if ((arguments.has("--pane") || arguments.has("--session") || arguments.has("--state") || arguments.has("--reason")
         || arguments.has("--release"))
        && verb != "worker")
        throw UsageError("--pane, --session, --state, --reason and --release are options of worker");
    if ((arguments.has("--width") || arguments.has("--color")) && verb != "show")
        throw UsageError("--width and --color are options of show");
    if ((arguments.has("--width") || arguments.has("--color")) && json)
        throw UsageError("--width and --color are options of the text, not of --json");
    const Look look{widthOf(arguments), arguments.has("--color")};
    TaskList list(dbPath(arguments), env.now);
    const auto show = [&](const Task& task) {
        if (json)
            out << toJson(task).dump(2) << "\n";
        else
            out << taskLine(task) << "\n";
    };
    if (verb == "list") {
        const std::string filter = arguments.has("--all") ? "all" : arguments.has("--today") ? "today" : "active";
        const auto tasks = list.list(filter, startOfDay(now));
        if (json) {
            Json rows = Json::array();
            for (const auto& task : tasks)
                rows.push_back(taskCard(list, task));
            out << rows.dump(2) << "\n";
        } else if (tasks.empty()) {
            out << "no tasks\n";
        } else {
            for (const auto& task : tasks)
                out << taskLine(task) << "\n";
        }
        return 0;
    }
    if (verb == "needs") {
        if (arguments.words.size() != 1)
            throw UsageError("needs takes no words");
        const Json needs = needsOwner(list);
        out << (json ? needs.dump(2) + "\n" : needsText(needs));
        return 0;
    }
    if (verb == "show") {
        const auto task = list.get(taskId(arguments, 1));
        if (!task)
            throw TaskError(std::format("{} is not in the task list", arguments.words[1]));
        const Json full = fullTask(list, *task);
        if (json) {
            out << full.dump(2) << "\n";
            return 0;
        }
        // The checks of its pull requests come from pr-wait, when the task has some.
        Json pulls = nullptr;
        if (!task->prs.empty()) {
            const StatusSources sources = sourcesOf(arguments, list, env, now);
            if (!sources.root.empty() && env.run)
                if (const auto said = env.run({sources.root + "/workspace/tools/pr-wait", "--status", "--json"}))
                    pulls = Json::parse(*said, nullptr, false);
        }
        // The account of the next verifier run, as the verifier would choose it now.
        std::string verifier;
        if (task->verify) {
            std::string why;
            const auto usageOf = [](const BotRow& bot) {
                return bot.stateDir.empty() ? Usage{} : readUsage(usagePath(bot.stateDir));
            };
            const auto chosen = chooseVerifier(*task, list.bots(), usageOf, now, &why, list.usageStop());
            verifier = chosen ? std::format("Claude in print mode on {} ({})", chosen->account, chosen->bot)
                              : "no verifier now: " + why;
        }
        out << taskText(full, pulls.is_discarded() ? Json(nullptr) : pulls, verifier, look);
        return 0;
    }
    if (verb == "add") {
        NewTask task;
        task.request = joined(arguments.words, 1);
        if (task.request.empty())
            throw UsageError("add needs the request");
        task.directory = arguments.value("--dir");
        if (!task.directory.empty()) {
            std::error_code error;
            const auto absolute = std::filesystem::weakly_canonical(
                std::filesystem::path(env.cwd.empty() ? std::filesystem::current_path(error).string() : env.cwd)
                    / task.directory,
                error);
            if (!error)
                task.directory = absolute.string();
        }
        task.umbrella = arguments.value("--umbrella");
        if (task.umbrella.empty() && !task.directory.empty())
            task.umbrella = findUmbrella(task.directory).name;
        task.bot = arguments.value("--bot");
        if (!task.bot.empty() && !validBot(task.bot))
            throw UsageError("--bot is the id of a bot");
        if (arguments.has("--big") && arguments.has("--small"))
            throw UsageError("a task is big or small, not both");
        task.size = arguments.has("--big") ? "big" : arguments.has("--small") ? "small" : "";
        task.routeStep = task.size.empty() && task.bot.empty() ? "" : "owner";
        task.verify = arguments.has("--verify");
        task.source = "cli";
        show(list.add(task));
    } else if (verb == "worker") {
        std::int64_t pane = 0;
        if (arguments.has("--pane")) {
            const std::string text = arguments.value("--pane");
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), pane);
            if (ec != std::errc() || end != text.data() + text.size() || pane < 0)
                throw UsageError("--pane is a non-negative pane id");
        }
        if (arguments.words.size() == 1) {
            if (!arguments.has("--pane") || pane <= 0 || arguments.value("--state") != "exited"
                || arguments.has("--release") || arguments.has("--session") || arguments.has("--bot"))
                throw UsageError("worker without a task id needs --pane ID (> 0) and --state exited");
            const auto exited = list.markWorkerPaneExited(pane, arguments.value("--reason"));
            if (json) {
                Json rows = Json::array();
                for (const auto& task : exited)
                    rows.push_back(toJson(task));
                out << rows.dump(2) << "\n";
            } else if (exited.empty()) {
                out << std::format("no worker on pane {}\n", pane);
            } else {
                for (const auto& task : exited)
                    out << taskLine(task) << "\n";
            }
            if (exited.empty())
                return 0;
        } else if (arguments.words.size() == 2) {
            const std::int64_t id = taskId(arguments, 1);
            if (arguments.has("--release")) {
                if (arguments.has("--pane") || arguments.has("--session"))
                    throw UsageError("--release takes no --pane or --session");
                const std::string expectedBot = arguments.has("--bot") ? botOf(arguments) : std::string();
                const std::string nextState =
                    arguments.has("--state") ? arguments.value("--state") : std::string("pending");
                if (nextState != "pending" && nextState != "failed")
                    throw UsageError("--release --state is pending or failed");
                const bool released = list.releaseSpawnLease(id, nextState, arguments.value("--reason"), expectedBot);
                if (const auto task = list.get(id))
                    show(*task);
                if (!released)
                    return 0;
            } else {
                if (arguments.has("--bot"))
                    throw UsageError("--bot on worker requires --release");
                if (!arguments.has("--pane") && !arguments.has("--session") && !arguments.has("--state")
                    && !arguments.has("--reason"))
                    throw UsageError("worker needs at least one of --pane, --session, --state or --reason");
                show(list.recordWorker(id, pane, arguments.value("--session"), arguments.value("--state"),
                                       arguments.value("--reason")));
            }
        } else {
            throw UsageError("worker takes a task id, or --pane ID --state exited");
        }
    } else if (verb == "route") {
        if (arguments.words.size() != 3)
            throw UsageError("route needs a task, then big or small");
        show(list.route(taskId(arguments, 1), arguments.words[2]));
    } else if (verb == "give") {
        if (arguments.words.size() != 3 || !validBot(arguments.words[2]))
            throw UsageError("give needs a task, then the id of a bot");
        show(list.give(taskId(arguments, 1), arguments.words[2]));
    } else if (verb == "cancel") {
        show(list.cancel(taskId(arguments, 1)));
    } else if (verb == "answer") {
        const std::int64_t id = taskId(arguments, 1);
        const std::string text = joined(arguments.words, 2);
        if (text.empty())
            throw UsageError("answer needs the answer");
        std::int64_t question = 0;
        if (arguments.has("--question")) {
            const std::string number = arguments.value("--question");
            const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), question);
            if (error != std::errc() || end != number.data() + number.size() || question <= 0)
                throw UsageError("--question is the number of a question");
        }
        // An answer comes from more than one place (two windows, a shell): a repeat, and an answer for a
        // question that is gone, change nothing, say so, and are no error.
        const AnswerOutcome outcome = list.answerQuestion(id, text, question);
        if (json)
            out << Json{{"task", std::format("T-{}", id)},
                        {"result", outcome.result},
                        {"reason", outcome.reason},
                        {"question", outcome.question ? toJson(*outcome.question) : Json(nullptr)}}
                       .dump(2)
                << "\n";
        else if (outcome.result == "answered")
            out << std::format("T-{}: answered\n", id);
        else
            out << outcome.reason << "\n";
        if (outcome.result != "answered")
            return 0;
    } else if (verb == "goal") {
        const std::int64_t id = taskId(arguments, 1);
        const std::string text = joined(arguments.words, 2);
        if (text.empty())
            throw UsageError("goal needs the text of the goal");
        if (text.size() > 500)
            throw UsageError("a goal has 500 bytes at most");
        // One more goal. New goals have no verdict, so the verdicts of the others go too.
        std::vector<std::string> goals;
        for (const auto& goal : list.goals(id))
            goals.push_back(goal.text);
        if (goals.size() >= 10)
            throw TaskError(std::format("T-{} has 10 goals already", id));
        if (std::find(goals.begin(), goals.end(), text) == goals.end())
            goals.push_back(text);
        list.setGoals(id, goals);
        const auto task = list.get(id);
        if (!task)
            throw TaskError(std::format("T-{} is not in the task list", id));
        if (json)
            out << fullTask(list, *task).dump(2) << "\n";
        else
            out << std::format("T-{}: {} {}\n", id, goals.size(), goals.size() == 1 ? "goal" : "goals");
    } else if (verb == "verify") {
        const std::int64_t id = taskId(arguments, 1);
        if (arguments.words.size() > 3
            || (arguments.words.size() == 3 && arguments.words[2] != "on" && arguments.words[2] != "off"))
            throw UsageError("verify takes a task, then on or off, or nothing to run the verifier now");
        if (arguments.words.size() == 3) {
            show(list.setVerify(id, arguments.words[2] == "on"));
        } else {
            // One run now, in this process: the command waits for it. Its name has the time and a random
            // part, so each call is a new run, also two in one second.
            VerifierSources sources = env.verifier;
            if (!sources.now)
                sources.now = now;
            const VerifyOutcome outcome =
                runVerifier(list, id, std::format("manual-{}-{}", now, verifierToken()), sources);
            if (json)
                out << Json{{"task", std::format("T-{}", id)},
                            {"result", outcome.result},
                            {"reason", outcome.reason},
                            {"verifier", outcome.verifier},
                            {"run", outcome.run},
                            {"met", outcome.met},
                            {"total", outcome.total},
                            {"not_met_streak", outcome.task.notMetStreak},
                            {"needs_owner", outcome.task.needsOwner}}
                           .dump(2)
                    << "\n";
            else if (outcome.result == "failed" || outcome.result == "stopped")
                out << std::format("T-{}: the check failed: {}\n", id, outcome.reason);
            else
                out << std::format("T-{}: {} of {} goals met, checked on the account of {}{}\n", id, outcome.met,
                                   outcome.total, outcome.verifier,
                                   outcome.reason.empty() ? "" : "\nNot met: " + outcome.reason);
            tellFleet(env);
            return outcome.result == "met" ? 0 : 1;
        }
    } else if (verb == "set") {
        if (arguments.words.size() > 3)
            throw UsageError("set takes a key and a value");
        if (arguments.words.size() == 3)
            list.setSetting(arguments.words[1], arguments.words[2]);
        Json values = Json::object();
        for (const auto& setting : listSettings())
            if (arguments.words.size() == 1 || setting.key == arguments.words[1])
                values[setting.key] = list.setting(setting.key);
        if (values.empty())
            throw TaskError(std::format("\"{}\" is no setting of the task list", arguments.words[1]));
        if (json) {
            out << values.dump(2) << "\n";
        } else {
            for (const auto& setting : listSettings())
                if (values.contains(setting.key))
                    out << std::format("{} = {}   ({})\n", setting.key, values[setting.key].get<std::string>(),
                                       setting.values);
        }
        if (arguments.words.size() != 3)
            return 0;
    }
    tellFleet(env);
    return 0;
}

/// Where the status and the rows read from: the tools of the workspace are under --root, else under the
/// work-root setting of the list, else under the folder of the repositories that holds the directory.
StatusSources sourcesOf(const Arguments& arguments, TaskList& list, const CliEnv& env, std::int64_t now)
{
    StatusSources sources;
    sources.run = env.run;
    if (env.locked)
        sources.locked = env.locked;
    sources.now = now;
    sources.dayStart = startOfDay(now);
    sources.root = arguments.value("--root");
    if (sources.root.empty())
        sources.root = list.setting("work-root");
    if (sources.root.empty()) {
        std::error_code error;
        sources.root = findWorkRoot(env.cwd.empty() ? std::filesystem::current_path(error).string() : env.cwd);
    }
    return sources;
}

int statusMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env, std::int64_t now)
{
    const Arguments arguments(args, 1, {"--json"}, {"--db", "--root"});
    if (!arguments.words.empty())
        throw UsageError("status takes no words");
    TaskList list(dbPath(arguments), env.now);
    const Json status = gatherStatus(list, sourcesOf(arguments, list, env, now));
    out << (arguments.has("--json") ? status.dump(2) + "\n" : statusText(status, now));
    return 0;
}

/// One line of JSON. Bytes that are not UTF-8 become U+FFFD, so that a text of the list never stops the output.
std::string jsonLine(const Json& value)
{
    return value.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
}

/// The path of this program, or "nocti" where the system does not tell it.
std::string ownPath()
{
    std::error_code error;
    const auto path = std::filesystem::read_symlink("/proc/self/exe", error);
    return error || path.empty() ? std::string("nocti") : path.string();
}

std::string_view trimAscii(std::string_view token)
{
    while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front())))
        token.remove_prefix(1);
    while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back())))
        token.remove_suffix(1);
    return token;
}

std::set<std::int64_t> parseLivePanes(std::string_view csv)
{
    std::set<std::int64_t> panes;
    while (!csv.empty()) {
        const auto comma = csv.find(',');
        const std::string_view token = trimAscii(csv.substr(0, comma));
        if (!token.empty()) {
            std::int64_t id = 0;
            const auto [end, ec] = std::from_chars(token.data(), token.data() + token.size(), id);
            if (ec != std::errc() || end != token.data() + token.size() || id <= 0)
                throw UsageError("--live-panes takes comma-separated positive pane ids");
            panes.insert(id);
        }
        if (comma == std::string_view::npos)
            break;
        csv.remove_prefix(comma + 1);
    }
    return panes;
}

std::set<std::string> parseLiveSessions(std::string_view csv)
{
    std::set<std::string> sessions;
    while (!csv.empty()) {
        const auto comma = csv.find(',');
        const std::string_view token = trimAscii(csv.substr(0, comma));
        if (!token.empty())
            sessions.emplace(token);
        if (comma == std::string_view::npos)
            break;
        csv.remove_prefix(comma + 1);
    }
    return sessions;
}

std::optional<std::int64_t> positivePaneId(const Json& entry)
{
    if (!entry.is_object())
        return std::nullopt;
    for (const char* key : {"id", "pane_id"}) {
        const auto it = entry.find(key);
        if (it == entry.end())
            continue;
        if (it->is_number_integer()) {
            const auto value = it->get<std::int64_t>();
            if (value > 0)
                return value;
        }
    }
    return std::nullopt;
}

void readLivePanesFromRunner(const CommandRunner& run, LiveInventory& live)
{
    if (!run)
        return;
    const auto output = run({"afterglow", "ctl", "ls", "--json"});
    if (!output)
        return;
    const Json parsed = Json::parse(*output, nullptr, false);
    if (!parsed.is_array())
        return;
    std::set<std::int64_t> panes;
    for (const auto& entry : parsed) {
        const auto id = positivePaneId(entry);
        if (!id)
            return;
        panes.insert(*id);
    }
    live.panesKnown = true;
    live.panes = std::move(panes);
}

int fleetMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env, std::int64_t now)
{
    const Arguments arguments(args, 1, {"--all", "--active", "--today"},
                              {"--db", "--root", "--id", "--live-panes", "--live-sessions"});
    static const std::set<std::string> verbs = {"lead",  "bots",  "open-tasks", "topbar",        "needs",
                                                "panel", "tasks", "spawn",      "dispatch-ready"};
    if (arguments.words.size() != 1 || !verbs.contains(arguments.words[0]))
        throw UsageError(
            "fleet needs one of lead, bots, open-tasks, topbar, needs, panel, tasks, spawn and dispatch-ready");
    const std::string& verb = arguments.words[0];
    const bool filter =
        arguments.has("--all") || arguments.has("--active") || arguments.has("--today") || arguments.has("--id");
    if (filter && verb != "tasks")
        throw UsageError("--all, --active, --today and --id are for fleet tasks");
    if ((arguments.has("--live-panes") || arguments.has("--live-sessions")) && verb != "dispatch-ready")
        throw UsageError("--live-panes and --live-sessions are for fleet dispatch-ready");
    TaskList list(dbPath(arguments), env.now);
    if (verb == "tasks") {
        std::vector<Task> tasks;
        if (arguments.has("--id")) {
            // One task, for a view that knows its id: the list can be long.
            const auto id = parseTaskName(arguments.value("--id"));
            if (!id)
                throw UsageError(std::format("\"{}\" is no id of a task (T-41)", arguments.value("--id")));
            if (const auto task = list.get(*id))
                tasks.push_back(*task);
        } else {
            tasks = list.list(arguments.has("--all")         ? "all"
                                  : arguments.has("--today") ? "today"
                                                             : "active",
                              startOfDay(now));
        }
        std::map<std::int64_t, std::pair<int, int>> goals;
        // taskListJson keeps the newest 500 tasks: only those need their goals.
        for (std::size_t i = tasks.size() > 500 ? tasks.size() - 500 : 0; i < tasks.size(); ++i) {
            const Task& task = tasks[i];
            int met = 0;
            const auto all = list.goals(task.id);
            for (const auto& goal : all)
                met += goal.verdict == "met";
            goals[task.id] = {met, int(all.size())};
        }
        out << jsonLine(taskListJson(tasks, list.bots(), list.openQuestions(), goals));
        return 0;
    }
    // Each command starts only the tools that its rows need: Agent Fleet stops a command after 5 seconds.
    StatusSources sources = sourcesOf(arguments, list, env, now);
    sources.slots =
        verb == "bots" || verb == "topbar" || verb == "panel" || verb == "needs" || verb == "dispatch-ready";
    sources.prWaits = verb == "needs" || verb == "panel";
    sources.sessions =
        verb == "topbar" || verb == "panel" || (verb == "dispatch-ready" && !arguments.has("--live-sessions"));
    FleetFacts facts = gatherFleet(list, sources);
    facts.program = env.program.empty() ? ownPath() : env.program;
    if (verb == "lead")
        out << rowsText(leadRows(facts), {{}, "violet"});
    else if (verb == "bots")
        out << rowsText(botRows(facts), botsHead(facts));
    else if (verb == "open-tasks")
        out << rowsText(openTaskRows(facts), openTasksHead(facts));
    else if (verb == "topbar")
        out << rowsText(topbarRows(facts));
    else if (verb == "needs")
        out << rowsText(needsRows(facts), needsHead());
    else if (verb == "panel")
        out << jsonLine(panelJson(facts));
    else if (verb == "dispatch-ready") {
        LiveInventory live;
        if (arguments.has("--live-panes")) {
            live.panesKnown = true;
            live.panes = parseLivePanes(arguments.value("--live-panes"));
        } else {
            readLivePanesFromRunner(sources.run, live);
        }
        if (arguments.has("--live-sessions")) {
            live.sessionsKnown = true;
            live.sessions = parseLiveSessions(arguments.value("--live-sessions"));
        }
        out << jsonLine(dispatchReadyJson(list, facts, sources.root, &live));
    } else
        out << jsonLine(spawnJson(facts));
    return 0;
}

int checkMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env)
{
    const Arguments arguments(args, 1, {"--json", "--color"}, {"--root", "--bot", "--db"});
    if (arguments.words.size() != 2)
        throw UsageError("check needs a directory and an agent (claude or agy)");
    if (arguments.words[1] != "claude" && arguments.words[1] != "agy")
        throw UsageError(std::format("\"{}\" is not claude or agy", arguments.words[1]));
    // A relative directory is under the directory of the command: `nocti check . claude` as a spawn check.
    std::string directory = arguments.words[0];
    if (!env.cwd.empty() && std::filesystem::path(directory).is_relative())
        directory = (std::filesystem::path(env.cwd) / directory).string();
    DirVerdict verdict = checkDirectory(directory, arguments.words[1], arguments.value("--root"));
    // With --bot: the configuration directory of this process is the bot's, and the usage of the bot.
    std::vector<std::string> warnings;
    if (verdict.ok && arguments.has("--bot")) {
        const std::string id = arguments.value("--bot");
        TaskList list(dbPath(arguments), env.now);
        std::optional<BotRow> found;
        for (auto& bot : list.bots())
            if (bot.bot == id)
                found = std::move(bot);
        if (!found) {
            verdict.ok = false;
            verdict.reason = std::format("{} is no bot of the task list", id);
        } else {
            if (arguments.words[1] == "claude") {
                const auto read = [&env](const std::string& name) -> std::optional<std::string> {
                    if (env.variable)
                        return env.variable(name);
                    const char* value = std::getenv(name.c_str());
                    return value ? std::optional<std::string>(value) : std::nullopt;
                };
                const std::string here =
                    recordedConfigDir(read("CLAUDE_CONFIG_DIR").value_or(""), read("HOME").value_or(""));
                if (found->configDir.empty()) {
                    warnings.push_back(std::format("no CLAUDE_CONFIG_DIR of {} is known before its first session", id));
                } else if (found->configDir != here) {
                    verdict.ok = false;
                    verdict.reason =
                        std::format("CLAUDE_CONFIG_DIR is {}, not the one of {} ({})", here, id, found->configDir);
                } else {
                    verdict.passed.push_back(std::format("CLAUDE_CONFIG_DIR is the one of {}", id));
                }
            }
            const int stop = list.usageStop();
            const auto now = env.now ? env.now() : std::int64_t(std::time(nullptr));
            if (!found->stateDir.empty()) {
                const Usage usage = readUsage(usagePath(found->stateDir));
                const std::string account = found->account.empty() ? id : found->account;
                for (const auto& [name, window] : {std::pair{"5h", usage.fiveHour}, std::pair{"7d", usage.sevenDay}})
                    if (window && (window->resetsAt == 0 || window->resetsAt > now) && window->used >= 80)
                        warnings.push_back(
                            std::format("{} {} at {}%, stop at {}%", account, name, int(window->used), stop));
            }
            if (found->cooldownUntil > now)
                warnings.push_back(std::format("{} cools down until {}", id, dayClockText(found->cooldownUntil, now)));
        }
    }
    if (arguments.has("--json")) {
        out << Json{{"ok", verdict.ok},
                    {"reason", verdict.reason},
                    {"kind", verdict.kind},
                    {"checkout", verdict.checkout},
                    {"umbrella", verdict.umbrella},
                    {"policy", verdict.policy},
                    {"passed", verdict.passed},
                    {"warnings", warnings}}
                   .dump(2)
            << "\n";
    } else {
        // With --color: the mark of a passed check green, of a warning yellow, the result muted or a refusal red.
        const bool color = arguments.has("--color");
        for (const auto& line : verdict.passed)
            out << partText("✓", Good, color) << " " << partText(line, {}, color) << "\n";
        for (const auto& line : warnings)
            out << partText("▲", Blocked, color) << " " << partText(line, {}, color) << "\n";
        if (verdict.ok)
            out << partText(std::format("ok: {} ({})", verdict.checkout, verdict.kind), Muted, color) << "\n";
        else
            out << partText(verdict.reason, Bad, color) << "\n";
    }
    return verdict.ok ? 0 : 1;
}

/// The bytes of a command line that a record of the ask hook keeps.
constexpr std::size_t AskCommandBytes = 297; ///< with the "…" of a cut line, 300

int askHookMode(const std::vector<std::string>& args, std::istream& in, std::ostream& out, const CliEnv& env)
{
    std::vector<AskRule> rules;
    // A hook that is set up wrong must not go by with no sign, and must not block every call either (the exit
    // status 2 of a hook does that): every Bash call then asks, and the reason says what is wrong.
    std::string problem;
    std::string bot;
    std::string db;
    try {
        const Arguments arguments(args, 1, {}, {"--rules", "--bot", "--db"});
        if (!arguments.words.empty())
            throw UsageError("ask-hook takes no words");
        if (arguments.has("--bot"))
            bot = botOf(arguments);
        db = arguments.value("--db");
        if (arguments.has("--rules")) {
            std::string error;
            const auto text = Bots::readFile(arguments.value("--rules"), &error);
            if (!text)
                problem = std::format("the ask rules {}: {}", arguments.value("--rules"),
                                      error.empty() ? "no such file" : error);
            else
                try {
                    rules = parseAskRules(Json::parse(*text, nullptr, false));
                } catch (const std::exception& wrong) {
                    problem = std::format("the ask rules {}: {}", arguments.value("--rules"), wrong.what());
                }
        }
    } catch (const UsageError& wrong) {
        problem = std::format("the command of the ask hook: {}", wrong.what());
    }
    // The call is read after the arguments, so that --help reads nothing.
    const Json hook = Json::parse(readAll(in), nullptr, false);
    if (!problem.empty())
        rules = {{".", std::format("{}. Correct it: until then, every command asks", problem), "ask", ""}};
    rules.insert(rules.end(), defaultAskRules().begin(), defaultAskRules().end());
    const auto field = [&hook](const char* key) {
        return hook.is_object() && hook.contains(key) && hook[key].is_string() ? hook[key].get<std::string>()
                                                                               : std::string();
    };
    // Another event than PreToolUse only closes records (the hooks reference of Claude Code names the fields):
    // - an event of a call that ended has `tool_use_id` (PostToolUse, PostToolUseFailure), and closes the
    //   record of that call;
    // - SessionEnd closes every record of the session;
    // - the end of a turn closes the records of its agent. SubagentStop has `agent_id`. Stop has none, and is
    //   of the main agent.
    // A subagent runs in the session of its parent, and can still wait at a call when the turn of the parent
    // ends. So Stop never closes the record of a subagent.
    const std::string event = field("hook_event_name");
    const auto answer = event.empty() || event == "PreToolUse" ? askHookAnswer(hook, rules) : std::nullopt;
    if (answer)
        out << answer->dump() << "\n" << std::flush;
    // With --bot, the task list keeps the reason while the call waits, so that a view shows it. A list that
    // cannot be written changes nothing of the answer.
    const std::string session = field("session_id");
    const std::string call = field("tool_use_id");
    const std::string agent = field("agent_id");
    const bool before = event.empty() || event == "PreToolUse";
    // A call with an id that asks nothing says nothing of the other calls. The session can wait at a call
    // while its other calls and its subagents go on.
    if (bot.empty() || session.empty() || (before && !answer && !call.empty()))
        return 0;
    try {
        TaskList list(db.empty() ? defaultTasksPath() : db, env.now);
        bool changed = false;
        if (answer) {
            const std::string command = hook["tool_input"]["command"].get<std::string>();
            changed = list.recordAsk(bot, session, field("cwd"), cutLine(command, AskCommandBytes),
                                     (*answer)["hookSpecificOutput"]["permissionDecisionReason"].get<std::string>(),
                                     call, agent);
        } else if (event == "SessionEnd") {
            changed = list.settleAsks(session) > 0;
        } else if (!before && !call.empty()) {
            changed = list.settleAsks(session, call) > 0;
        } else if (event == "SubagentStop" && agent.empty()) {
            // No subagent is named: nothing closes. The main agent can still wait at its own call.
        } else {
            // The end of the turn of an agent. Also a call with no id that asks nothing (a client that gives
            // none): its agent went on.
            changed = list.settleAgentAsks(session, agent) > 0;
        }
        if (changed)
            tellFleet(env);
    } catch (const std::exception&) {
        // No list: the prompt of the client still says the reason.
    }
    return 0;
}

/// `nocti config BOT [--width N]`: what the task list and the rule table say of one bot, for a view, in lines of
/// N cells at most. It reads no env file.
int configMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env, std::int64_t now)
{
    const Arguments arguments(args, 1, {"--color"}, {"--db", "--rules", "--width"});
    if (arguments.words.size() != 1 || !validBot(arguments.words[0]))
        throw UsageError("config needs the id of one bot");
    const std::size_t width = widthOf(arguments);
    const std::string id = arguments.words[0];
    TaskList list(dbPath(arguments), env.now);
    const auto bots = list.bots();
    const auto found = std::find_if(bots.begin(), bots.end(), [&](const BotRow& bot) {
        return bot.bot == id;
    });
    if (found == bots.end())
        throw TaskError(std::format("{} is no bot of the task list", id));
    const BotRow& bot = *found;
    std::vector<AskRule> rules;
    if (arguments.has("--rules")) {
        std::string error;
        const auto text = Bots::readFile(arguments.value("--rules"), &error);
        if (!text)
            throw TaskError(std::format("the ask rules {}: {}", arguments.value("--rules"),
                                        error.empty() ? "no such file" : error));
        rules = parseAskRules(Json::parse(*text, nullptr, false));
    }
    rules.insert(rules.end(), defaultAskRules().begin(), defaultAskRules().end());
    // With --color: the labels muted, the values plain. With --width: a value that does not fit goes on under
    // the column of the values.
    const bool color = arguments.has("--color");
    const auto print = [&out, color, width](const Line& line) {
        if (width == 0) {
            out << lineText(line, color) << "\n";
            return;
        }
        for (const auto& made : wrapLine(line, width, color))
            out << made.text << "\n";
    };
    static constexpr std::size_t LabelCells = 12;
    const auto field = [&print](const std::string& label, const std::string& value) {
        print(Line{{{std::format("{:<{}}", label, LabelCells), Muted}, {value, {}}}, LabelCells});
    };
    // "a tag: no tag without the owner's word" is "a tag" in the list.
    const auto subject = [](const std::string& reason) {
        const auto colon = reason.find(':');
        return colon == std::string::npos ? reason : reason.substr(0, colon);
    };
    std::vector<std::string> asks;
    std::vector<std::string> passes;
    for (const auto& rule : rules) {
        auto& into = rule.action == "pass" ? passes : asks;
        const std::string name = subject(rule.reason.empty() ? rule.pattern : rule.reason);
        if (std::find(into.begin(), into.end(), name) == into.end())
            into.push_back(name);
    }
    passes.push_back("a merge");
    passes.push_back("git push --force-with-lease");
    const auto joinNames = [](const std::vector<std::string>& parts) {
        std::string line;
        for (const auto& name : parts)
            line += (line.empty() ? "" : " · ") + name;
        return line;
    };
    field("bot",
          bot.bot + (bot.account.empty() ? "" : " · " + bot.account) + " · "
              + (bot.agent.empty() ? std::string("no agent") : bot.agent));
    field("roles", bot.roles.empty() ? std::string("every role") : bot.roles);
    if (bot.agent == "router") {
        field("model", bot.models.empty() ? std::string("none") : bot.models);
        return 0;
    }
    field("models", bot.models.empty() ? std::string("the default of the account") : bot.models);
    field("config dir", bot.configDir.empty() ? std::string("not known before its first session") : bot.configDir);
    field("reviewer", "a subagent on the account of the bot");
    // The verifier of a task of this bot, as it would be chosen now.
    Task probe;
    probe.bot = bot.bot;
    probe.account = bot.account;
    std::string why;
    const auto usageOf = [](const BotRow& row) {
        return row.stateDir.empty() ? Usage{} : readUsage(usagePath(row.stateDir));
    };
    const auto verifier = chooseVerifier(probe, bots, usageOf, now, &why, list.usageStop());
    field("verifier",
          "opt-in for each task · "
              + (verifier ? std::format("Claude in print mode on {} ({})", verifier->account, verifier->bot)
                          : "none now: " + why));
    field("ask before", joinNames(asks));
    field("no ask", joinNames(passes));
    print(Line{{{"A rule can make a bot ask. It never allows what the settings of the client deny.", Muted}}, 0});
    return 0;
}

/// Ends the cooldown of @p bot when its account answered a session at @p since, as its usage readings show.
void endCooldownByUsage(const Arguments& arguments, const std::string& bot, const CliEnv& env, std::int64_t since)
{
    try {
        const std::string db = dbPath(arguments);
        std::error_code error;
        if (!std::filesystem::exists(db, error))
            return; // no list: no cooldown, and a status line makes none
        if (TaskList(db, env.now).endCooldown(bot, since, "a reading of the usage below the limit"))
            tellFleet(env);
    } catch (const std::exception&) {
        // The status line stays silent. The file keeps the time of the answer, so the next write tries again.
    }
}

int usageMode(const std::vector<std::string>& args, std::istream& in, std::ostream& out, const CliEnv& env,
              std::int64_t now)
{
    const Arguments arguments(args, 1, {"--json", "--agy"}, {"--bot", "--state", "--db"});
    const std::string verb = arguments.words.empty() ? "" : arguments.words[0];
    const std::string bot = botOf(arguments);
    const std::string path = usagePath(stateDirOf(arguments, bot));
    if (verb == "record") {
        const Json reading = Json::parse(readAll(in), nullptr, false);
        if (!reading.is_object())
            return 0; // no status line JSON: nothing to record
        const Usage before = readUsage(path);
        const auto with = [&](const Usage& usage) {
            return arguments.has("--agy") ? withAgyUsage(usage, reading, now) : withStatusLine(usage, reading, now);
        };
        const Usage merged = with(before);
        Usage after = before;
        after.context = merged.context;
        std::string session = fieldText(reading, "session_id");
        if (session.size() > 64)
            session.clear();
        const std::int64_t since = noteSession(after, session, with({}), now);
        // The windows are those of the session with the newest answer: an idle one repeats an older answer.
        const bool newest = since && std::all_of(after.sessions.begin(), after.sessions.end(), [&](const auto& one) {
                                return one.second.since <= since;
                            });
        if (newest) {
            after.fiveHour = merged.fiveHour;
            after.sevenDay = merged.sevenDay;
        }
        // The status line runs often: write the file only for a new value, or each minute for the age.
        const auto known = before.sessions.find(session);
        const bool seen = !since || (known != before.sessions.end() && now - known->second.seen < 60);
        if (since != now && seen && sameReadings(before, after, 60))
            return 0;
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
        const bool written = writeUsage(path, after);
        if (newest && !anyFull(after, now))
            endCooldownByUsage(arguments, bot, env, since);
        return written ? 0 : 1;
    }
    if (verb == "show") {
        const Usage usage = readUsage(path);
        bool inCooldown = false;
        try {
            const std::string db = dbPath(arguments);
            std::error_code ec;
            if (std::filesystem::exists(db, ec)) {
                TaskList list(db, env.now);
                for (const auto& row : list.bots()) {
                    if (row.bot == bot) {
                        inCooldown = row.cooldownUntil > now;
                        break;
                    }
                }
            }
        } catch (const std::exception&) {
            // Unreadable task list leaves cooldown false.
        }
        const Pacing pacing = computePacing(usage, now, inCooldown);
        if (arguments.has("--json")) {
            Json body = toJson(usage, now);
            body["pacing"] = toJson(pacing);
            out << body.dump(2) << "\n";
        } else {
            out << std::format("{}: 5h {}, 7d {}, context {}\n", bot, windowText(usage.fiveHour, now, FiveHourMaxAge),
                               windowText(usage.sevenDay, now, SevenDayMaxAge),
                               windowText(usage.context, now, ContextMaxAge));
            if (pacing.level != "normal") {
                out << std::format("pacing: {} (max {} {})", pacing.level, pacing.maxSubagents,
                                   pacing.maxSubagents == 1 ? "subagent" : "subagents");
                if (!pacing.reason.empty())
                    out << ": " << pacing.reason;
                out << "\n";
            }
        }
        return 0;
    }
    throw UsageError("usage needs record or show");
}

int cooldownMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env, std::int64_t now)
{
    const Arguments arguments(args, 1, {"--clear"}, {"--bot", "--state", "--db", "--seconds"});
    const std::string bot = botOf(arguments);
    TaskList list(dbPath(arguments), env.now);
    if (arguments.has("--clear")) {
        list.setCooldown(bot, 0, "");
        out << std::format("{}: no cooldown\n", bot);
        tellFleet(env);
        return 0;
    }
    std::int64_t fallback = 3600;
    if (arguments.has("--seconds")) {
        const std::string text = arguments.value("--seconds");
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), fallback);
        if (error != std::errc() || end != text.data() + text.size() || fallback < 60 || fallback > 7 * 86400)
            throw UsageError("--seconds is a whole number from 60 to 604800");
    }
    const std::int64_t until = cooldownEnd(readUsage(usagePath(stateDirOf(arguments, bot))), now, fallback);
    list.setCooldown(bot, until, "a rate limit");
    out << std::format("{}: cooldown until {}\n", bot, dayClockText(until, now));
    tellFleet(env);
    return 0;
}

int hookMode(const std::vector<std::string>& args, std::istream& in, std::ostream& out, std::int64_t now)
{
    const Arguments arguments(args, 0, {"--hook"}, {"--bot", "--event", "--state"});
    if (!arguments.words.empty())
        throw UsageError("--hook takes no words");
    const std::string bot = arguments.has("--bot") ? botOf(arguments) : DefaultBot;
    const std::string stateDir = stateDirOf(arguments, bot);
    const std::string path = sessionPath(stateDir);
    // Read stdin after arguments, so --help reads nothing.
    const Json hook = Json::parse(readAll(in), nullptr, false);
    if (!hook.is_object()) {
        out << "{}\n";
        return 0;
    }
    std::error_code error;
    const bool persistState = std::filesystem::exists(path, error) || std::filesystem::is_directory(stateDir, error)
        || arguments.has("--state");
    std::optional<SessionLock> fileFlock;
    if (persistState)
        fileFlock.emplace(stateDir);
    const bool hasSessionFile = std::filesystem::exists(path, error);
    SessionState state = hasSessionFile ? readSessionState(path) : SessionState{};
    if (state.bot.empty())
        state.bot = bot;
    bool lineFresh = false;
    if (!hasSessionFile || (!state.active && state.updatedAt == 0)) {
        struct stat st{};
        const std::string linePath = stateDir + "/line";
        if (::stat(linePath.c_str(), &st) == 0) {
            const std::int64_t mtime = static_cast<std::int64_t>(st.st_mtime);
            const std::int64_t wallNow = Bots::unixNow();
            lineFresh = (wallNow - mtime < 600);
        }
    }
    const Json decision = handleSessionHook(state, hook, arguments.value("--event"), now, lineFresh);
    if (persistState)
        writeSessionState(path, state);
    out << decision.dump() << "\n";
    return 0;
}

std::uint64_t parseUintOption(const Arguments& arguments, const char* option)
{
    const std::string text = arguments.value(option);
    std::uint64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size())
        throw UsageError(std::format("{} must be a non-negative integer", option));
    return value;
}

void checkAllowedOptions(const Arguments& arguments, const std::set<std::string>& allowed, const std::string& context)
{
    for (const auto& [opt, ignored] : arguments.options) {
        (void)ignored;
        if (!allowed.contains(opt))
            throw UsageError(std::format("{} is not an option of {}", opt, context));
    }
}

int mailMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env, std::int64_t now)
{
    const Arguments arguments(
        args, 1, {"--unread", "--json"},
        {"--from", "--to", "--kind", "--task", "--ipc-dir", "--bot", "--after", "--ack", "--limit", "--pid", "--cwd"},
        {{"send", 2}});
    if (arguments.words.empty())
        throw UsageError("mail needs one of send, read, peers or register");
    const std::string& verb = arguments.words[0];
    static const std::map<std::string, std::set<std::string>> verbOptions = {
        {"send", {"--from", "--to", "--kind", "--task", "--ipc-dir", "--json"}},
        {"read", {"--bot", "--after", "--unread", "--ack", "--limit", "--ipc-dir", "--json"}},
        {"peers", {"--ipc-dir", "--json"}},
        {"register", {"--bot", "--pid", "--task", "--cwd", "--ipc-dir", "--json"}},
    };
    const auto allowed = verbOptions.find(verb);
    if (allowed == verbOptions.end())
        throw UsageError(std::format("\"{}\" is not send, read, peers or register", verb));
    checkAllowedOptions(arguments, allowed->second, "mail " + verb);
    if (arguments.has("--ipc-dir") && arguments.value("--ipc-dir").empty())
        throw UsageError("--ipc-dir must not be empty");
    const bool json = arguments.has("--json");
    if (verb == "send") {
        const std::string from = arguments.value("--from");
        const std::string to = arguments.value("--to");
        if (!validBot(from))
            throw UsageError("--from BOT is needed: 1 to 32 lowercase letters, digits and dashes");
        if (!validBot(to))
            throw UsageError("--to BOT is needed: 1 to 32 lowercase letters, digits and dashes");
        std::int64_t task = 0;
        if (arguments.has("--task")) {
            const auto parsed = parseTaskName(arguments.value("--task"));
            if (!parsed)
                throw UsageError("--task is the id of a task, such as T-41");
            task = *parsed;
        }
        const std::string body = joined(arguments.words, 1);
        if (body.empty())
            throw UsageError("send needs the message text");
        const std::string dir = arguments.has("--ipc-dir") ? arguments.value("--ipc-dir") : defaultIpcDir();
        const MailMessage sent = sendMail(dir, from, to, body, arguments.value("--kind"), task, now);
        if (json)
            out << toJson(sent).dump(2) << "\n";
        else
            out << std::format("#{} {} -> {} [{}]: {}\n", sent.seq, sent.from, sent.to, sent.kind,
                               cutLine(sent.body, 120));
        return 0;
    }
    if (verb == "read") {
        if (arguments.words.size() != 1)
            throw UsageError("read takes no extra words");
        const std::string bot = botOf(arguments);
        if (arguments.has("--after") && arguments.has("--unread"))
            throw UsageError("--after and --unread cannot be used together");
        ReadMailOptions opts;
        if (arguments.has("--after"))
            opts.afterSeq = parseUintOption(arguments, "--after");
        opts.unreadOnly = arguments.has("--unread");
        if (arguments.has("--limit")) {
            const std::uint64_t rawLimit = parseUintOption(arguments, "--limit");
            if (rawLimit < 1 || rawLimit > MaxMailboxMessages)
                throw UsageError(std::format("--limit must be from 1 to {}", MaxMailboxMessages));
            opts.limit = static_cast<std::size_t>(rawLimit);
        }
        const std::uint64_t ackSeq = arguments.has("--ack") ? parseUintOption(arguments, "--ack") : 0;
        const std::string dir = arguments.has("--ipc-dir") ? arguments.value("--ipc-dir") : defaultIpcDir();
        if (ackSeq > 0)
            ackMail(dir, bot, ackSeq);
        const ReadMailResult result = readMail(dir, bot, opts);
        if (json) {
            Json messages = Json::array();
            for (const auto& message : result.messages)
                messages.push_back(toJson(message));
            out << Json{{"bot", bot},
                        {"ack_seq", result.ackSeq},
                        {"last_seq", result.lastSeq},
                        {"messages", std::move(messages)}}
                       .dump(2)
                << "\n";
        } else if (result.messages.empty()) {
            out << "no messages\n";
        } else {
            for (const auto& message : result.messages)
                out << std::format("#{} {} {} [{}]{}: {}\n", message.seq, clockText(message.at), message.from,
                                   message.kind, message.task ? std::format(" (T-{})", message.task) : std::string(),
                                   cutLine(message.body, 160));
        }
        return 0;
    }
    if (verb == "peers") {
        if (arguments.words.size() != 1)
            throw UsageError("peers takes no extra words");
        const std::string dir = arguments.has("--ipc-dir") ? arguments.value("--ipc-dir") : defaultIpcDir();
        const auto peers = livePeers(dir, now);
        if (json) {
            Json rows = Json::array();
            for (const auto& peer : peers)
                rows.push_back(toJson(peer));
            out << rows.dump(2) << "\n";
        } else if (peers.empty()) {
            out << "no live peers\n";
        } else {
            for (const auto& peer : peers)
                out << std::format("{}  pid {}{}{}\n", peer.bot, peer.pid,
                                   peer.task ? std::format("  T-{}", peer.task) : std::string(),
                                   peer.cwd.empty() ? std::string() : "  " + peer.cwd);
        }
        return 0;
    }
    if (arguments.words.size() != 1)
        throw UsageError("register takes no extra words");
    PeerInfo peer;
    peer.bot = botOf(arguments);
    if (arguments.has("--pid")) {
        const std::string text = arguments.value("--pid");
        std::int64_t pid = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), pid);
        if (ec != std::errc() || end != text.data() + text.size() || pid < 0
            || pid > static_cast<std::int64_t>(std::numeric_limits<pid_t>::max()))
            throw UsageError("--pid must be a valid non-negative process id");
        peer.pid = pid;
    } else {
        peer.pid = ::getpid();
    }
    if (arguments.has("--task")) {
        const auto parsed = parseTaskName(arguments.value("--task"));
        if (!parsed)
            throw UsageError("--task is the id of a task, such as T-41");
        peer.task = *parsed;
    }
    if (arguments.has("--cwd")) {
        peer.cwd = arguments.value("--cwd");
    } else {
        std::error_code ec;
        peer.cwd = env.cwd.empty() ? std::filesystem::current_path(ec).string() : env.cwd;
    }
    peer.updatedAt = now;
    const std::string dir = arguments.has("--ipc-dir") ? arguments.value("--ipc-dir") : defaultIpcDir();
    const PeerInfo saved = registerPeer(dir, peer);
    if (json)
        out << toJson(saved).dump(2) << "\n";
    else
        out << std::format("{} registered (pid {})\n", saved.bot, saved.pid);
    return 0;
}

std::string systemLine(const SystemRow& sys)
{
    std::string line = std::format("{} {} · {} · {} · {} {}", sys.name, sys.status, sys.kind, sys.host, sys.slots,
                                   sys.slots == 1 ? "slot" : "slots");
    if (!sys.arch.empty())
        line += " · " + sys.arch;
    if (!sys.gpu.empty())
        line += " · " + sys.gpu;
    if (!sys.tags.empty()) {
        line += " [";
        for (std::size_t i = 0; i < sys.tags.size(); ++i)
            line += (i ? "," : "") + sys.tags[i];
        line += "]";
    }
    if (!sys.notes.empty())
        line += " · " + cutLine(sys.notes, 80);
    return line;
}

std::vector<std::string> splitSystemTags(const Arguments& arguments)
{
    std::vector<std::string> out;
    const auto collect = [&](const char* option) {
        for (const std::string& raw : arguments.values(option)) {
            std::string_view rest = raw;
            while (!rest.empty()) {
                const auto comma = rest.find(',');
                const std::string_view token = trimAscii(rest.substr(0, comma));
                if (!token.empty())
                    out.emplace_back(token);
                if (comma == std::string_view::npos)
                    break;
                rest.remove_prefix(comma + 1);
            }
        }
    };
    collect("--tag");
    collect("--tags");
    return out;
}

int systemsMode(const std::vector<std::string>& args, std::ostream& out, const CliEnv& env)
{
    const Arguments arguments(
        args, 1, {"--json"},
        {"--db", "--host", "--kind", "--arch", "--gpu", "--slots", "--tag", "--tags", "--status", "--notes"});
    const bool json = arguments.has("--json");
    const std::string verb = arguments.words.empty() ? "list" : arguments.words[0];
    static const std::map<std::string, std::set<std::string>> verbOptions = {
        {"list", {"--kind", "--db", "--json"}},
        {"add",
         {"--host", "--kind", "--arch", "--gpu", "--slots", "--tag", "--tags", "--status", "--notes", "--db",
          "--json"}},
        {"status", {"--notes", "--db", "--json"}},
        {"remove", {"--db", "--json"}},
    };
    const auto allowed = verbOptions.find(verb);
    if (allowed == verbOptions.end())
        throw UsageError(std::format("\"{}\" is not list, add, status or remove", verb));
    checkAllowedOptions(arguments, allowed->second, "systems " + verb);

    if (verb == "list") {
        if (arguments.words.size() > 1)
            throw UsageError("list takes no extra words");
        TaskList list(dbPath(arguments), env.now);
        const auto rows = list.systems(arguments.value("--kind"));
        if (json) {
            Json array = Json::array();
            for (const auto& row : rows)
                array.push_back(toJson(row));
            out << array.dump(2) << "\n";
        } else if (rows.empty()) {
            out << "no systems\n";
        } else {
            for (const auto& row : rows)
                out << systemLine(row) << "\n";
        }
        return 0;
    }
    if (verb == "add") {
        if (arguments.words.size() != 2)
            throw UsageError("add needs NAME");
        if (!arguments.has("--host"))
            throw UsageError("add needs --host HOST");
        if (!arguments.has("--kind"))
            throw UsageError("add needs --kind TYPE");
        SystemRow row;
        row.name = arguments.words[1];
        row.host = arguments.value("--host");
        row.kind = arguments.value("--kind");
        row.arch = arguments.value("--arch");
        row.gpu = arguments.value("--gpu");
        if (arguments.has("--slots")) {
            const std::string text = arguments.value("--slots");
            int slots = 0;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), slots);
            if (ec != std::errc() || end != text.data() + text.size() || slots < 1 || slots > 64)
                throw UsageError("--slots must be a whole number from 1 to 64");
            row.slots = slots;
        }
        row.tags = splitSystemTags(arguments);
        if (arguments.has("--status")) {
            if (arguments.value("--status").empty())
                throw UsageError("--status must not be empty");
            row.status = arguments.value("--status");
        }
        row.notes = arguments.value("--notes");
        TaskList list(dbPath(arguments), env.now);
        const SystemRow saved = list.registerSystem(row);
        if (json)
            out << toJson(saved).dump(2) << "\n";
        else
            out << systemLine(saved) << "\n";
        tellFleet(env);
        return 0;
    }
    if (verb == "status") {
        if (arguments.words.size() != 3)
            throw UsageError("status needs NAME and online, offline or busy");
        const std::optional<std::string> notes =
            arguments.has("--notes") ? std::optional<std::string>(arguments.value("--notes")) : std::nullopt;
        TaskList list(dbPath(arguments), env.now);
        const SystemRow saved = list.setSystemStatus(arguments.words[1], arguments.words[2], notes);
        if (json)
            out << toJson(saved).dump(2) << "\n";
        else
            out << systemLine(saved) << "\n";
        tellFleet(env);
        return 0;
    }
    if (arguments.words.size() != 2)
        throw UsageError("remove needs NAME");
    const std::string& name = arguments.words[1];
    TaskList list(dbPath(arguments), env.now);
    const bool removed = list.removeSystem(name);
    if (json)
        out << Json{{"name", name}, {"removed", removed}}.dump(2) << "\n";
    else
        out << std::format("{}: {}\n", name, removed ? "removed" : "not registered");
    if (removed)
        tellFleet(env);
    return 0;
}

int preharnessMode(const std::vector<std::string>& args, std::ostream& out)
{
    const Arguments arguments(args, 1, {"--json"}, {});
    if (arguments.words.empty())
        throw UsageError("preharness needs test");
    const std::string& verb = arguments.words[0];
    if (verb != "test")
        throw UsageError(std::format("\"{}\" is not test", verb));
    if (arguments.words.size() > 2)
        throw UsageError("test takes at most one FILE");
    const bool json = arguments.has("--json");
    Preharness::SelfTestResult report;
    if (arguments.words.size() == 2) {
        const std::string& file = arguments.words[1];
        if (file.empty())
            throw UsageError("FILE must not be empty");
        Preharness::loadRuleSetFile(file, report);
    } else {
        report = Preharness::selfTestBuiltIns();
    }
    if (json) {
        out << Json{{"ok", report.ok},
                    {"rules", report.rulesChecked},
                    {"cases", report.casesChecked},
                    {"errors", report.errors}}
                   .dump(2, ' ', false, Json::error_handler_t::replace)
            << "\n";
    } else if (report.ok) {
        out << std::format("ok: {} rules, {} test cases passed\n", report.rulesChecked, report.casesChecked);
    } else {
        out << std::format("failed: {} rules, {} test cases, {} {}\n", report.rulesChecked, report.casesChecked,
                           report.errors.size(), report.errors.size() == 1 ? "error" : "errors");
        for (const auto& error : report.errors)
            out << "  " << error << "\n";
    }
    return report.ok ? 0 : 1;
}

} // namespace

std::optional<int> runCli(const std::vector<std::string>& args, std::istream& in, std::ostream& out, std::ostream& err,
                          const CliEnv& given)
{
    static const std::set<std::string> modes = {"tasks", "status", "check",  "ask-hook", "usage",   "cooldown",
                                                "route", "fleet",  "config", "mail",     "systems", "preharness"};
    if (args.empty())
        return std::nullopt;
    const bool isMode = modes.contains(args[0]);
    const bool isHook = !isMode && args[0].starts_with("-") && std::ranges::contains(args, std::string("--hook"));
    if (!isMode && !isHook)
        return std::nullopt;
    if (isMode && args[0] == "route")
        return runRouteCli(std::vector<std::string>(args.begin() + 1, args.end()), out, err);
    CliEnv env = given;
    if (!env.run) {
        // The rows of `fleet` are for Agent Fleet, which stops a command after 5 seconds. Most `fleet` modes start
        // at most two tools (`panel` and `dispatch-ready` start up to three: `run-slot`, `pr-wait` or `afterglow ctl
        // ls`, and `afterglow mux ls`), so each tool gets 2 seconds.
        const int seconds = isMode && args[0] == "fleet" ? 2 : 5;
        env.run = [seconds](const std::vector<std::string>& argv) {
            return runCommand(argv, seconds);
        };
    }
    // NOCTI_FLEET_REFRESH=0 in the environment turns the refresh off, as the key of the env file does for a bot.
    if (!env.fleetRefresh) {
        const char* refresh = std::getenv("NOCTI_FLEET_REFRESH");
        env.fleetRefresh = !(refresh && std::string(refresh) == "0");
    }
    const std::int64_t now = env.now ? env.now() : Bots::unixNow();
    const std::string label = isHook ? std::string("--hook") : args[0];
    try {
        if (isHook)
            return hookMode(args, in, out, now);
        if (args[0] == "tasks")
            return tasksMode(args, out, env, now);
        if (args[0] == "status")
            return statusMode(args, out, env, now);
        if (args[0] == "fleet")
            return fleetMode(args, out, env, now);
        if (args[0] == "check")
            return checkMode(args, out, env);
        if (args[0] == "config")
            return configMode(args, out, env, now);
        if (args[0] == "ask-hook")
            return askHookMode(args, in, out, env);
        if (args[0] == "usage")
            return usageMode(args, in, out, env, now);
        if (args[0] == "mail")
            return mailMode(args, out, env, now);
        if (args[0] == "systems")
            return systemsMode(args, out, env);
        if (args[0] == "preharness")
            return preharnessMode(args, out);
        return cooldownMode(args, out, env, now);
    } catch (const HelpWanted&) {
        out << modeUsages().at(label);
        return 0;
    } catch (const UsageError& error) {
        err << "nocti " << label << ": " << error.what() << "\n";
        return 2;
    } catch (const std::exception& error) {
        // A refusal of the task list, or a file that is not what it should be.
        err << "nocti " << label << ": " << error.what() << "\n";
        return 1;
    }
}

std::optional<int> readBotArgs(const std::vector<std::string>& args, BotArgs& into, std::ostream& out,
                               std::ostream& err)
{
    into = BotArgs{};
    into.bot = DefaultBot;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& argument = args[i];
        if (argument == "--help" || argument == "-h") {
            out << "usage: nocti [--bot ID] [--env FILE] [--active]   the bot, an MCP server on stdio for a session\n"
                   "       nocti [--bot ID] [--env FILE] --daemon     a router bot, with no session\n"
                   "       nocti --hook [--bot ID] [--event EVENT] [--state DIR]  an Antigravity lifecycle hook\n"
                   "       nocti --version | --help | -h\n"
                   "       nocti MODE [ARG...]                        a command that is no bot\n"
                   "The modes are tasks, status, fleet, check, config, ask-hook, usage, cooldown, route, mail, "
                   "systems and preharness.\n"
                   "nocti MODE --help prints the usage of a mode.\n";
            return 0;
        }
        if (argument == "--version") {
            out << "nocti " << Version << "\n";
            return 0;
        }
        if (argument == "--env" || argument == "--bot") {
            if (i + 1 >= args.size()) {
                err << "nocti: " << argument << " needs a value\n";
                return 2;
            }
            (argument == "--env" ? into.envPath : into.bot) = args[++i];
        } else if (argument == "--active") {
            into.active = true;
        } else if (argument == "--daemon") {
            into.daemon = true;
        } else if (argument.starts_with("-")) {
            err << "nocti: " << argument << " is no option. nocti --help prints the usage\n";
            return 2;
        } else {
            err << "nocti: \"" << argument << "\" is no mode. nocti --help prints the usage\n";
            return 2;
        }
    }
    return std::nullopt;
}

} // namespace Nocti
