// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Status.h"
#include "Tasks.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Nocti {

/// @p text as one line that a view can show: each control character, line or paragraph separator and
/// bidirectional control is a space, bytes that are not UTF-8 are U+FFFD, and the line is cut at a character
/// to @p bytes bytes at most, with "…" when it was longer.
std::string cleanText(const std::string& text, std::size_t bytes);

/// A character of a text as a terminal shows it: its UTF-8 bytes and the cells that it takes (0 for a mark that
/// joins the character before it, 2 for a wide character, else 1).
struct TextCell
{
    std::string text;
    int cells = 1;
};

/// The characters of @p text with their cells, as cleanText cleans them: a hidden character is a space, and a
/// byte that is not UTF-8 is U+FFFD.
std::vector<TextCell> textCells(const std::string& text);

/// A part of a text that a view shows in one color: a tone of Agent Fleet (muted, strong, accent, working,
/// blocked, done, error, idle or violet), or the default color for an empty tone.
struct Span
{
    std::string text;
    std::string tone;
};

/// A text of a row: a line of spans. A rich text of one span with no tone prints as a plain string.
struct Rich
{
    std::vector<Span> spans;
    Rich() = default;
    Rich(std::string text) // NOLINT(google-explicit-constructor): a plain text is a rich text
        : spans{{std::move(text), {}}}
    {
    }
    Rich(const char* text)
        : Rich(std::string(text))
    {
    }
    Rich(std::initializer_list<Span> parts)
        : spans(parts)
    {
    }
    /// The text of all spans.
    std::string plain() const;
    bool empty() const
    {
        return plain().empty();
    }
};

/// One row for Agent Fleet of Afterglow, as a command of `sections`, `topbar_items` or `needs_command` prints
/// it (docs/AGENT-FLEET.md of Afterglow, "Rows of a command").
struct Row
{
    struct Action
    {
        std::string title;
        std::vector<std::string> argv; ///< run with no shell
        /// With a text, a click asks for a text with this title, and the text is one more argument of argv.
        std::string prompt;
    };
    Rich title;
    std::string state; ///< working, blocked, done, error or idle; empty: no icon
    std::string icon; ///< one character in place of the icon of the state; empty: the icon of the state
    std::string badge; ///< a short text at the right of the title, in the color of the state
    std::optional<int> meter; ///< 0 to 100
    std::string meterLabel; ///< with a text, the meter is a line of its own: "LABEL ▬▬▬ N%"
    std::vector<Rich> lines;
    std::string varName; ///< the `agent_` user variable of the pane that the row links, with varValue
    std::string varValue;
    /// Agent Fleet draws the context, the open request and the subagents of the linked pane under the row.
    bool paneDetails = false;
    bool options = false; ///< the actions are the answers of a question: one row each
    std::string footer; ///< a muted line after the actions
    /// Joins the open permission request of the linked pane, as one card ("merge": "request"). Only the row of a
    /// call that an ask rule stopped does: a question of the same pane is a card of its own.
    bool mergeRequest = false;
    std::string liveness = {}; ///< works, waits, quiet or gone; empty: omitted
    bool ended = false; ///< true when the backing session has ended
    std::vector<Action> actions;
};

/// What a command prints beside its rows: a muted text after the count of a section or of the "Needs you"
/// tab, and the tone of a section.
struct RowsHead
{
    std::string subtitle;
    std::string tone;
};

/// The limits of Agent Fleet for the rows of a command. The printed rows stay inside them.
namespace RowLimits {
constexpr std::size_t Rows = 32;
constexpr std::size_t Bytes = 64 * 1024; ///< of the whole output
constexpr std::size_t Title = 128;
constexpr std::size_t Lines = 8;
constexpr std::size_t Line = 256;
constexpr std::size_t Var = 64; ///< of the name and of the value of a pane variable
constexpr std::size_t Actions = 4;
constexpr std::size_t ActionTitle = 24;
constexpr std::size_t Spans = 16; ///< of one rich text
constexpr std::size_t Badge = 16;
constexpr std::size_t MeterLabel = 12;
constexpr std::size_t Footer = 256;
constexpr std::size_t Prompt = 128;
constexpr std::size_t Subtitle = 64;
} // namespace RowLimits

/// `{"rows": [...]}` for @p rows, inside the limits: each text is clean and cut, a row keeps its first 8 lines
/// and 4 actions, and a link to a pane whose name or value is over 64 bytes goes. Past 32 rows, or past the
/// bytes of the output, the last rows go, and one row in their place says how many. @p head adds `subtitle`
/// and `tone` when they are not empty.
nlohmann::json rowsJson(const std::vector<Row>& rows, const RowsHead& head = {});
/// The text that a command prints: rowsJson on one line. Bytes that are not UTF-8 never stop it.
std::string rowsText(const std::vector<Row>& rows, const RowsHead& head = {});

/// What the rows are made of, read one time for a command.
struct FleetFacts
{
    /// The facts of `nocti status` (gatherStatus). A source that the command did not ask is null.
    nlohmann::json status;
    /// The router.json of each bot with the agent `router`, by the id of the bot. Null when it has none yet.
    std::map<std::string, nlohmann::json> routers;
    /// The active tasks that have a report, by their name ("T-41").
    std::map<std::string, bool> reports;
    /// The oldest question with no answer of each active task, by the name of the task.
    std::map<std::string, std::string> questions;
    /// The count of the questions with no answer of each active task, by the name of the task.
    std::map<std::string, std::int64_t> questionCounts;
    /// The settings of the list, by key.
    std::map<std::string, std::string> settings;
    int usageStop = 95; ///< the setting usage-stop
    std::string root; ///< the folder that holds the repositories, or empty
    /// The first word of the command line of an action that runs nocti: the path of this program, so that
    /// Agent Fleet needs no nocti on its PATH.
    std::string program = "nocti";
    std::int64_t now = 0;
};

/// Reads the facts. StatusSources says which of the slots, the PR waits and the sessions the command needs.
FleetFacts gatherFleet(TaskList& tasks, const StatusSources& sources);

/// The rows of the LEAD section: one card for each router (its model, its score and time, the routes of today
/// and the open tasks).
std::vector<Row> leadRows(const FleetFacts& facts);
/// The rows of the BOTS section: one card for each bot that is no router. The badge is its task. The lines
/// are its roles, place and goals, its step, its directory, its usage windows with their age and its cooldown,
/// then a line for each note: a build slot that it holds or waits for, its questions, a wait for the owner,
/// "report sent" and the last verifier run. The meter is the context of its last session. A card links the
/// pane whose `agent_x_account` is the account of the bot, and asks for the details of that pane.
std::vector<Row> botRows(const FleetFacts& facts);
/// The subtitle of the BOTS section: the usage stop.
RowsHead botsHead(const FleetFacts& facts);
/// The rows of the TASKS section: one row for each open task, with its size and why it stays open.
std::vector<Row> openTaskRows(const FleetFacts& facts);
/// The subtitle of the TASKS section: the open tasks and the tasks done today.
RowsHead openTasksHead(const FleetFacts& facts);
/// The rows of the top bar item: "slots N/2 held · M waits", then the age of the oldest session of a bot.
std::vector<Row> topbarRows(const FleetFacts& facts);

/// One source of rows for the "Needs you" tab: it adds its rows to @p rows.
using RowSource = void (*)(const FleetFacts& facts, std::vector<Row>& rows);
/// The sources of the "Needs you" tab, in the order of the tab. This list is the one place where a new kind
/// of row goes (a question of a task, a verdict of the verifier): write a RowSource, and add it here. What
/// the source reads that FleetFacts does not hold yet goes into FleetFacts and gatherFleet.
const std::vector<RowSource>& needsSources();
/// The subtitle of the "Needs you" tab.
RowsHead needsHead();
/// The rows of the "Needs you" tab: those of every source of needsSources().
std::vector<Row> needsRows(const FleetFacts& facts);

/// What the `bots` package draws and offers, in one object: `tabs` (slots, board, pr_waits and notices, each
/// with a `label`, a `header` and `rows` of `text` and `state`, and of `task`, `slot` or `url` where a row
/// has one), `requests` (for each claimed task, the `line` and the `text` of its request line), `slots`
/// (each slot with its state, its holder and whether `run-slot --free` can stop it), `settings` (the on and
/// off settings of the list) and `tools` (the paths of `run-slot` and `change`).
nlohmann::json panelJson(const FleetFacts& facts);
/// The task list of the package: `tasks` (each with its `id`, the `title` of its row, its state, bot,
/// directory and pull requests, and with the `number` and the `text` of its oldest `question` of @p open, or
/// null) and `bots` (the ids of the bots that take tasks). Of more than 500 tasks, the last 500 stay.
nlohmann::json taskListJson(const std::vector<Task>& tasks, const std::vector<BotRow>& bots,
                            const std::vector<Question>& open = {},
                            const std::map<std::int64_t, std::pair<int, int>>& goals = {});
/// What the spawn steps of the package offer: `bots` (each with its `id`, `agent`, whether a session holds
/// its lock, and the `title` of its row with the usage), `tasks` (the open ones), `root`, `workspace` and
/// `worktrees` (the worktrees of the change sets under @p facts.root, each with `path` and `title`).
nlohmann::json spawnJson(const FleetFacts& facts);

/// Atomically selects and leases open tasks ready for fresh worker auto-spawning, after expiring stale
/// `spawning` leases and reconciling active workers against @p live (when provided or when `facts.status["sessions"]`
/// is present), checking `auto-spawn`, `max-workers`, build slots, bot quota/cooldowns and umbrella-aware
/// `checkDirectory()`.
nlohmann::json dispatchReadyJson(TaskList& list, const FleetFacts& facts, const std::string& root = {},
                                 const LiveInventory* live = nullptr);

} // namespace Nocti
