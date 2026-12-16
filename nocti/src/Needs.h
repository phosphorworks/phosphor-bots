// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Tasks.h"

#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

namespace Nocti {

/// What waits for the owner, as data for a view (`nocti tasks needs --json`, and `needs` of `nocti status`): a
/// list of items, the oldest first. Every item has `kind`, `bot`, `task` (the id as "T-4", or null), `text` (one
/// line), `since` and `actions`. An action is a `label` and an `argv`, the command line that does it, as a list
/// with no shell.
///
/// | kind     | What                                            | More keys                                           |
/// | question | an open question of a task (task_ask)           | question, options, answer_argv                      |
/// | slot     | a build slot that one run holds over 15 minutes | slot, key                                           |
/// | ask      | a call that a rule of the ask hook stopped      | reason, command, session, call, agent, directory    |
/// | verify   | a task with 3 verifier runs in a row not met    | streak, not_met (goal, text, note), reason, request |
///
/// A question has one action for each of its options. `answer_argv` is the command line of an answer in other
/// words: the view adds the words of the answer to it. The `bot` of a question is the bot that has the task now,
/// or the bot that asked for a task with no bot. @p program is the first word of each command line.
nlohmann::json needsOwner(TaskList& list, const std::string& program = "nocti");

/// A task as a card of a view shows it: toJson(task), and `report_sent` (the task has a report), `report_at`,
/// `goals_total`, `goals_met` and `verify_line` (Verifier.h: "3/3 goals met · nocti did the work", or empty).
nlohmann::json taskCard(TaskList& list, const Task& task);

/// The same as text, one item to a line, for a terminal.
std::string needsText(const nlohmann::json& needs);

} // namespace Nocti
