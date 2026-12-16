// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Nocti {

/// The folders of the value @p path of PATH that are absolute paths, in their order. An empty folder and a
/// relative folder go. Such a folder names files of the directory where a program runs, and that directory
/// can be the checkout of a task.
std::string absoluteFolders(const std::string& path);

/// Runs a command with no terminal input, and waits for it for at most @p seconds. Gives its standard output,
/// or nothing when it could not start, ended with a status other than 0 or took too long. A command that takes
/// too long is stopped, with the processes that it started.
/// The command line is an argument list: no shell reads it. A program that the list names with no slash is
/// found only in the absolute folders of PATH, and not at all when PATH is not set.
std::optional<std::string> runCommand(const std::vector<std::string>& argv, int seconds = 5);

/// For the tests of runCommand itself: while it lives, the programs @p programs (as the first argument names
/// them) start under the test marker BOTS_TEST (TestGuard.h). Without this, only a stub of the test run
/// starts there.
class AllowCommandsUnderTest
{
public:
    explicit AllowCommandsUnderTest(std::vector<std::string> programs);
    ~AllowCommandsUnderTest();
    AllowCommandsUnderTest(const AllowCommandsUnderTest&) = delete;
    AllowCommandsUnderTest& operator=(const AllowCommandsUnderTest&) = delete;

private:
    std::vector<std::string> m_programs;
};

/// How the bot starts the commands of other programs. The tests give their own, so no test starts a program
/// of the user (aglow, afterglow, the tools of the workspace).
using CommandRunner = std::function<std::optional<std::string>(const std::vector<std::string>& argv)>;

/// One start of a program that reads its standard input and prints an answer: the verifier, and the `git` and
/// `gh` commands of its evidence.
struct ProcessRequest
{
    std::vector<std::string> argv; ///< an argument list: no shell reads it
    std::string directory; ///< Where it runs. Empty: where this process runs.
    std::vector<std::string> environment; ///< the whole environment, each entry NAME=VALUE
    std::string input; ///< what it reads on its standard input
    int seconds = 60; ///< how long it may take
    const std::atomic<bool>* cancel = nullptr; ///< set to true, it stops the program
};

struct ProcessResult
{
    bool started = false; ///< false: no such program, or no directory
    bool late = false; ///< it took too long or was stopped, and its processes are gone
    int status = -1; ///< Its exit status. -1 when a signal ended it.
    std::string output; ///< its standard output, a megabyte at most
    bool truncated = false; ///< it printed more than that, and the rest is gone
};

/// Starts the program of @p request with its environment, in its directory, and waits for it. The program is
/// found on the PATH of this process. Its error output goes nowhere. A program that takes too long is
/// stopped, with the processes that it started. Under the test marker only a stub of the test run starts.
ProcessResult runProcess(const ProcessRequest& request);

/// How the verifier starts `claude`, `git` and `gh`. The tests give their own.
using ProcessRunner = std::function<ProcessResult(const ProcessRequest& request)>;

/// What the bot tells Agent Fleet of the Afterglow window that shows its pane. Each call runs
/// `aglow run agent-fleet COMMAND` on a thread of its own, so a tool's answer never waits for it, and a
/// failure (no window, no Afterglow) is ignored with no log line.
class Fleet
{
public:
    /// @p refresh: NOCTI_FLEET_REFRESH. @p pane: AFTERGLOW_PANE_ID of the bot's process, empty outside a pane.
    Fleet(bool refresh, std::string pane, CommandRunner runner = {});
    ~Fleet();
    Fleet(const Fleet&) = delete;
    Fleet& operator=(const Fleet&) = delete;

    /// After a write to the task list: Agent Fleet reads its external sections again.
    void refresh();
    /// After a relayed permission answer: the state of the bot's pane (working or idle). Only inside a pane.
    void report(const std::string& state);
    /// The user variables of the bot's pane that Agent Fleet shows in the header of the pane (`agent_x_NAME`),
    /// each as a name and a value. An empty value takes the field away. A value loses its control characters
    /// and is cut to 64 bytes, the most that Agent Fleet keeps. Of two calls that name one variable, the value
    /// of the later call stays. Only inside a pane.
    void paneVars(const std::vector<std::pair<std::string, std::string>>& vars);
    /// Waits for the calls that still run (the destructor, and the tests).
    void join();

private:
    void start(std::vector<std::string> argv);
    void start(std::function<void()> call);

    bool m_refresh;
    std::string m_pane;
    CommandRunner m_runner;
    struct Calls;
    std::unique_ptr<Calls> m_calls;
};

} // namespace Nocti
