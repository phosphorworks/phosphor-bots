// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Fleet.h"
#include "Verifier.h"

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace Nocti {

/// What the command modes read besides their arguments. The tests give their own.
struct CliEnv
{
    CommandRunner run; ///< starts run-slot, pr-wait, afterglow and aglow; none: runCommand
    std::function<std::int64_t()> now; ///< none: the clock
    std::string cwd; ///< empty: the process's
    /// Whether a write tells Agent Fleet to read the list again. None: yes, unless the process variable
    /// NOCTI_FLEET_REFRESH is 0.
    std::optional<bool> fleetRefresh;
    /// The path of this program, for the command lines that `fleet` prints. Empty: the path of the process.
    std::string program;
    VerifierSources verifier; ///< what `tasks verify` reads and starts; its defaults: the real program
    /// The value of a process variable, or none, for `check --bot`. None: the process's own variables.
    std::function<std::optional<std::string>(const std::string&)> variable;
    /// Checks whether a bot's lock file is held. None: flockHeld.
    std::function<bool(const std::string& path)> locked = {};
};

/// The modes of `nocti` that are commands, not a bot: `tasks`, `status`, `fleet`, `check`, `config`, `ask-hook`,
/// `usage`, `cooldown`, `route`, `mail`, `systems` and `preharness`. They read no env file and need no bot. Returns the
/// exit status, or nothing when @p args (without the program's name) name none of them. --help or -h, before the text
/// of a task, prints the usage of the mode on @p out and does nothing else.
///
///   nocti tasks [list [--all|--active|--today] | show T-N | add [--dir DIR] [--umbrella NAME] [--bot BOT]
///               [--big|--small] [--verify] REQUEST... | worker T-N [--pane ID] [--session NAME] [--state STATE]
///               [--reason TEXT] | worker T-N --release [--bot ID] [--state pending|failed] [--reason TEXT] |
///               worker --pane ID --state exited [--reason TEXT] | route T-N big|small | give T-N BOT | cancel T-N |
///               answer T-N [--question N] TEXT... | needs | goal T-N TEXT... | verify T-N [on|off] |
///               set [KEY [VALUE]]] [--json] [--db FILE] [--root DIR]
///   nocti status [--json] [--root DIR] [--db FILE]
///   nocti fleet lead | bots | open-tasks | topbar | needs [--root DIR] [--db FILE]   rows for Agent Fleet, as JSON
///   nocti fleet panel | spawn [--root DIR] [--db FILE]           what the `bots` package shows, as JSON
///   nocti fleet dispatch-ready [--live-panes LIST] [--live-sessions LIST] [--root DIR] [--db FILE]
///   nocti fleet tasks [--all|--active|--today|--id T-N] [--root DIR] [--db FILE]   the task list of the `bots` package
///   nocti check DIR AGENT [--root ROOT] [--bot ID [--db FILE]] [--json]
///   nocti config ID [--rules FILE] [--db FILE] [--width N] [--color]
///                                                what the list and the ask rules say of one bot
///   nocti ask-hook [--rules FILE] [--bot ID] [--db FILE]   a PreToolUse hook: the call on standard input. With
///                                                  --bot, also a PostToolUse, PostToolUseFailure, Stop,
///                                                  SubagentStop and SessionEnd hook
///   nocti --hook [--bot ID] [--event EVENT] [--state DIR]   an Antigravity lifecycle hook: reads the hook JSON on
///                                                  standard input, updates session.json, and prints the decision
///   nocti usage record --bot ID [--agy] [--state DIR] [--db FILE]   the status line JSON on standard input
///   nocti usage show --bot ID [--state DIR] [--db FILE] [--json]
///   nocti cooldown --bot ID [--clear] [--seconds N] [--state DIR] [--db FILE]   a StopFailure hook
///   nocti route text [--parent TEXT] [--] TEXT... | eval FILE [--record OUT]   the local model of the route (Route.h)
///   nocti mail send --from BOT --to BOT [--kind KIND] [--task T-N] [--ipc-dir DIR] [--json] [--] TEXT...
///   nocti mail read --bot BOT [--after SEQ | --unread] [--ack SEQ] [--limit N] [--ipc-dir DIR] [--json]
///   nocti mail peers [--ipc-dir DIR] [--json]
///   nocti mail register --bot BOT [--pid PID] [--task T-N] [--cwd DIR] [--ipc-dir DIR] [--json]
///   nocti systems [list [--kind TYPE]] | add NAME --host HOST --kind TYPE [--arch ARCH] [--gpu GPU] [--slots N]
///                 [--tag TAG] [--tags LIST] [--status STATUS] [--notes TEXT] | status NAME online|offline|busy
///                 [--notes TEXT] | remove NAME   [--db FILE] [--json]
///   nocti preharness test [FILE] [--json]   validates and self-tests built-in rules or a JSON rule file
std::optional<int> runCli(const std::vector<std::string>& args, std::istream& in, std::ostream& out, std::ostream& err,
                          const CliEnv& env = {});

/// The command line of the bot: what `nocti` reads when it names no mode.
struct BotArgs
{
    std::string envPath; ///< --env FILE; empty: ~/.config/<bot>/<bot>.env
    std::string bot; ///< --bot ID; readBotArgs gives DefaultBot of Config.h when none
    bool active = false; ///< --active: the session activates the bot
    bool daemon = false; ///< --daemon: a router bot
};

/// Reads @p args (without the program's name) as the command line of the bot, into @p into, which it sets anew. Returns
/// the exit status when the program ends here: --help and -h print the usage on @p out (0), and --version prints the
/// version (0). An unknown option, a word, or --env or --bot without its value prints an error on @p err (2). No
/// server starts in these cases. Returns nothing when the bot runs.
std::optional<int> readBotArgs(const std::vector<std::string>& args, BotArgs& into, std::ostream& out,
                               std::ostream& err);

} // namespace Nocti
