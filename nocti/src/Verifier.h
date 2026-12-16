// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Fleet.h"
#include "Tasks.h"
#include "Usage.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Nocti {

/// The verifier of a task: one run of Claude Code in print mode that reads the work and gives a verdict for
/// each goal. It is opt-in for each task (Task::verify). It runs in the directory of the task, on the account
/// of another bot, with no MCP server, four built-in tools and a short allow list.

/// BotRow::configDir of a bot whose sessions use the default configuration directory of Claude Code.
inline const std::string DefaultConfigDir = "default";

/// How the list records the configuration directory @p path of a Claude bot, so that one directory has one
/// name: with no `.` and `..` parts and no slash at its end. The default directory of Claude Code
/// (`HOME/.claude`), and an empty @p path, are DefaultConfigDir.
std::string recordedConfigDir(const std::string& path, const std::string& home);

/// The seconds that one run of the verifier may take.
constexpr int VerifierSeconds = 900;
/// The bytes of a note of a verdict that the list keeps.
constexpr std::size_t VerdictNoteBytes = 500;

/// The built-in tools of a run, and the calls that it may make with them. Nothing else runs: the permission
/// mode `dontAsk` refuses every call that the allow list does not have.
const std::vector<std::string>& verifierTools();
const std::vector<std::string>& verifierAllowList();

/// The command line of a run, with @p model when it is not empty. `--setting-sources user` keeps the settings
/// of the checkout out of the run, because the work can change them. The prompt goes to the standard input:
/// `--tools`, `--allowedTools` and `--mcp-config` take every word after them up to the next option.
std::vector<std::string> verifierArgv(const std::string& model);

/// The environment of a run, from @p parent (each entry NAME=VALUE). It has no variable of the session that
/// started this process (CLAUDE*, ANTHROPIC*), of the bots (NOCTI_*, DISCORD*) or of Afterglow (AFTERGLOW_*).
/// It has no name that holds TOKEN. CLAUDE_CONFIG_DIR is @p configDir. For DefaultConfigDir the variable is
/// not set, and Claude Code uses its default directory.
std::vector<std::string> verifierEnvironment(const std::vector<std::string>& parent, const std::string& configDir);

/// What the verifier reads on its standard input: the request, the goals with their numbers, the report, the
/// pull requests, and the form of the verdict.
/// @p token is the mark of the run, which the verdict must repeat.
std::string verifierPrompt(const Task& task, const std::vector<Goal>& goals, const std::optional<Report>& report,
                           const std::string& token);

/// A new mark of a run: 16 hexadecimal digits that nobody knows before the run.
std::string verifierToken();

/// The model of the role `verifier` in NOCTI_MODELS as written ("worker=a,verifier=b"). Empty when none.
std::string verifierModel(const std::string& models);

/// The bot of @p bots whose account runs the verifier of @p task. It is a Claude bot that:
/// - has a configuration directory that the list knows;
/// - has an account and a configuration directory other than those of the bot of the task;
/// - takes the role `verifier`, or names no roles;
/// - is in no cooldown;
/// - has its known five-hour and seven-day usage under @p usageStop percent.
/// Of more than one, the bot with the lower seven-day usage runs it, and a bot with no reading comes last.
/// For a task of an Antigravity bot, or of no bot, every such Claude bot can. A task of a Claude bot that
/// names no account gets no verifier, because no account can be told from its own. When no bot can, the
/// function gives nothing, and @p why says the reason.
std::optional<BotRow> chooseVerifier(const Task& task, const std::vector<BotRow>& bots,
                                     const std::function<Usage(const BotRow&)>& usageOf, std::int64_t now,
                                     std::string* why = nullptr, int usageStop = 101);

/// The verdicts that a run printed, or why it printed none.
struct ParsedVerdict
{
    std::vector<Goal> goals; ///< position, verdict and note of each goal, in the order of the positions
    std::string problem; ///< empty when the verdict is valid
    bool ok() const
    {
        return problem.empty();
    }
};

/// Reads the verdict of a run from its output @p text, for a task with @p goalCount goals. The verdict is the
/// last JSON object of the text that has `goals` and the mark @p token of the run as `run`, so text around it
/// does not matter:
///
///     {"run": "TOKEN", "goals": [{"goal": 1, "verdict": "met", "note": "..."},
///                                {"goal": 2, "verdict": "not met", "note": "..."}]}
///
/// The mark is in the prompt after the report. So an object that the report holds, and that the verifier
/// repeats, is no verdict. Only an object that stands by itself in the text counts. The reader does not look
/// inside an object, and it stops at a brace that never closes.
/// The verdict is valid only when every goal from 1 to @p goalCount has one entry, with `met` or `not met`.
/// A goal that is missing, a goal two times, another verdict and no JSON are all no verdict.
ParsedVerdict parseVerdict(const std::string& text, std::size_t goalCount, const std::string& token);

/// What one run of the verifier did.
struct VerifyOutcome
{
    /// met, not met, failed (the check gave no valid verdict), or stopped (the process ended the run: nothing
    /// was written, and the report stays due)
    std::string result;
    std::string reason; ///< for failed: why. For not met: the goals that are not met, with their notes
    std::string verifier; ///< The bot whose account ran it. Empty when none could.
    std::string run; ///< the name of the run
    int met = 0;
    int total = 0;
    Task task; ///< the task after the run
};

/// What a run reads and starts. The tests give their own.
struct VerifierSources
{
    ProcessRunner run; ///< Starts `claude`. None: runProcess.
    std::function<Usage(const BotRow&)> usageOf; ///< none: the usage file of the bot's state folder
    std::function<std::vector<std::string>()> environment; ///< none: the environment of this process
    std::function<std::string()> token; ///< the mark of a run; none: verifierToken
    std::int64_t now = 0; ///< 0: the clock
    const std::atomic<bool>* cancel = nullptr; ///< set to true, it stops the run
};

/// Runs the verifier of the task @p id as the run @p run, and writes the result to @p list. A valid verdict
/// goes to the goals, and counts for the runs in a row with a goal not met. Every other run that ended is a
/// failed check with its reason, and never `met`. The reasons are: no bot that can verify, no directory, a run
/// that did not start, a run that took too long, an exit status other than 0, output of more than a megabyte,
/// and output with no valid verdict. A run that the cancel flag stops is no check: it writes nothing, and its
/// result is `stopped`. Throws TaskError for a task that the list does not have, that did not opt in, or
/// that has no goals.
VerifyOutcome runVerifier(TaskList& list, std::int64_t id, const std::string& run, const VerifierSources& sources);

/// One line for a view: "3/3 goals met · nocti did the work", "2/3 goals met", "check failed: REASON", or
/// empty for a task that no run checked.
std::string verifyLine(const Task& task, const std::vector<Goal>& goals);

} // namespace Nocti
