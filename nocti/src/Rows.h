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

/// One row for Agent Fleet of Afterglow, as a command of `sections`, `topbar_items` or `needs_command` prints
/// it (docs/AGENT-FLEET.md of Afterglow, "Rows of a command").
struct Row
{
    struct Action
    {
        std::string title;
        std::vector<std::string> argv; ///< run with no shell
    };
    std::string title;
    std::string state; ///< working, blocked, done, error or idle; empty: no icon
    std::optional<int> meter; ///< 0 to 100
    std::vector<std::string> lines;
    std::string varName; ///< the `agent_` user variable of the pane that the row links, with varValue
    std::string varValue;
    std::vector<Action> actions;
};

/// The limits of Agent Fleet for the rows of a command. The printed rows stay inside them.
namespace RowLimits {
constexpr std::size_t Rows = 32;
constexpr std::size_t Bytes = 64 * 1024; ///< of the whole output
constexpr std::size_t Title = 128;
constexpr std::size_t Lines = 4;
constexpr std::size_t Line = 256;
constexpr std::size_t Var = 64; ///< of the name and of the value of a pane variable
constexpr std::size_t Actions = 4;
constexpr std::size_t ActionTitle = 24;
} // namespace RowLimits

/// `{"rows": [...]}` for @p rows, inside the limits: each text is clean and cut, a row keeps its first 4 lines
/// and 4 actions, and a link to a pane whose name or value is over 64 bytes goes. Past 32 rows, or past the
/// bytes of the output, the last rows go, and one row in their place says how many.
nlohmann::json rowsJson(const std::vector<Row>& rows);
/// The text that a command prints: rowsJson on one line. Bytes that are not UTF-8 never stop it.
std::string rowsText(const std::vector<Row>& rows);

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
    /// The settings of the list, by key.
    std::map<std::string, std::string> settings;
    std::string root; ///< the folder that holds the repositories, or empty
    /// The first word of the command line of an action that runs nocti: the path of this program, so that
    /// Agent Fleet needs no nocti on its PATH.
    std::string program = "nocti";
    std::int64_t now = 0;
};

/// Reads the facts. StatusSources says which of the slots, the PR waits and the sessions the command needs.
FleetFacts gatherFleet(TaskList& tasks, const StatusSources& sources);

/// The rows of the Bots section: one card for each router, one for each other bot (account, task, roles,
/// agent, directory, usage windows with their age, cooldown, the wait for a build slot, "report sent", the
/// last verifier run), then
/// one row that counts the tasks and lists the open ones. A card links the pane whose `agent_x_account` is
/// the account of the bot.
std::vector<Row> botRows(const FleetFacts& facts);
/// The rows of the top bar item: "slots N/2 held · M waits", then the age of the oldest session of a bot.
std::vector<Row> topbarRows(const FleetFacts& facts);

/// One source of rows for the "Needs you" tab: it adds its rows to @p rows.
using RowSource = void (*)(const FleetFacts& facts, std::vector<Row>& rows);
/// The sources of the "Needs you" tab, in the order of the tab. This list is the one place where a new kind
/// of row goes (a question of a task, a verdict of the verifier): write a RowSource, and add it here. What
/// the source reads that FleetFacts does not hold yet goes into FleetFacts and gatherFleet.
const std::vector<RowSource>& needsSources();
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
                            const std::vector<Question>& open = {});
/// What the spawn steps of the package offer: `bots` (each with its `id`, `agent`, whether a session holds
/// its lock, and the `title` of its row with the usage), `tasks` (the open ones), `root`, `workspace` and
/// `worktrees` (the worktrees of the change sets under @p facts.root, each with `path` and `title`).
nlohmann::json spawnJson(const FleetFacts& facts);

} // namespace Nocti
