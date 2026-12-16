// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Fleet.h"

#include "Rows.h"
#include "TestGuard.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace Nocti {

namespace {

std::set<std::string>& allowedForTests()
{
    static std::set<std::string> programs;
    return programs;
}

/// The file that execvp would start for @p program: the name itself with a slash in it, else the first
/// file of PATH with that name that the user may run. Empty when there is none.
std::string programPath(const std::string& program)
{
    if (program.find('/') != std::string::npos)
        return program;
    const char* path = std::getenv("PATH");
    std::string_view rest = path ? path : "";
    while (!rest.empty()) {
        const auto colon = rest.find(':');
        const std::string folder(rest.substr(0, colon));
        rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
        const std::string file = (folder.empty() ? std::string(".") : folder) + "/" + program;
        if (::access(file.c_str(), X_OK) == 0)
            return file;
    }
    return {};
}

} // namespace

AllowCommandsUnderTest::AllowCommandsUnderTest(std::vector<std::string> programs)
    : m_programs(std::move(programs))
{
    allowedForTests().insert(m_programs.begin(), m_programs.end());
}

AllowCommandsUnderTest::~AllowCommandsUnderTest()
{
    for (const auto& program : m_programs)
        allowedForTests().erase(program);
}

std::optional<std::string> runCommand(const std::vector<std::string>& argv, int seconds)
{
    if (argv.empty())
        return std::nullopt;
    if (Bots::underTest()) {
        // A test gives its own runner. Only the stubs of the test run may start here.
        const std::string program = programPath(argv[0]);
        const std::string problem = Bots::sandboxProblem();
        if (!problem.empty() || (!Bots::programAllowedUnderTest(program) && !allowedForTests().contains(argv[0])))
            Bots::refuseUnderTest("the command " + argv[0] + (argv.size() > 1 ? " " + argv[1] : std::string())
                                  + (problem.empty() ? std::string() : " (" + problem + ")"));
    }
    int out[2];
    if (::pipe2(out, O_CLOEXEC) != 0)
        return std::nullopt;
    std::vector<char*> args;
    for (const auto& argument : argv)
        args.push_back(const_cast<char*>(argument.c_str()));
    args.push_back(nullptr);
    const pid_t child = ::fork();
    if (child < 0) {
        ::close(out[0]);
        ::close(out[1]);
        return std::nullopt;
    }
    if (child == 0) {
        // Only async-signal-safe calls from here: the bot has other threads.
        // A process group of its own, so that a stop reaches what the command started too.
        ::setpgid(0, 0);
        // A daemon blocks its end signals in every thread. The command gets them again.
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        const int null = ::open("/dev/null", O_RDWR);
        if (null >= 0) {
            ::dup2(null, STDIN_FILENO);
            ::dup2(null, STDERR_FILENO);
            if (null > STDERR_FILENO)
                ::close(null);
        }
        ::dup2(out[1], STDOUT_FILENO);
        ::execvp(args[0], args.data());
        ::_exit(127);
    }
    ::close(out[1]);
    std::string text;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    bool late = false;
    for (;;) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
            late = true;
            break;
        }
        pollfd waiting{out[0], POLLIN, 0};
        const int ready = ::poll(&waiting, 1, int(left));
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0) {
            late = true;
            break;
        }
        char buffer[4096];
        const ssize_t count = ::read(out[0], buffer, sizeof buffer);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        // A megabyte is more than any answer the bot reads.
        if (text.size() < (1U << 20))
            text.append(buffer, size_t(count));
    }
    ::close(out[0]);
    if (late) {
        // This process's own child and what it started, by the process group that the child made.
        if (::kill(-child, SIGKILL) != 0)
            ::kill(child, SIGKILL);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) { }
    if (late || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return std::nullopt;
    return text;
}

struct Fleet::Calls
{
    struct Call
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::mutex mutex;
    std::vector<Call> calls;
    /// The pane variables that no call wrote yet, by name: the newest value of each one.
    std::mutex varsMutex;
    std::map<std::string, std::string> vars;
    /// One call writes pane variables at a time, so that an older value never lands after a newer one.
    std::mutex writeMutex;
};

Fleet::Fleet(bool refresh, std::string pane, CommandRunner runner)
    : m_refresh(refresh)
    , m_pane(std::move(pane))
    , m_runner(runner ? std::move(runner) : CommandRunner([](const std::vector<std::string>& argv) {
        return runCommand(argv, 3);
    }))
    , m_calls(std::make_unique<Calls>())
{
}

Fleet::~Fleet()
{
    join();
}

void Fleet::start(std::vector<std::string> argv)
{
    start([runner = m_runner, argv = std::move(argv)] {
        runner(argv);
    });
}

void Fleet::start(std::function<void()> work)
{
    const std::lock_guard lock(m_calls->mutex);
    // Join the calls that ended, and only those: a tool's answer never waits for a call that still runs.
    std::erase_if(m_calls->calls, [](Calls::Call& call) {
        if (!call.done->load())
            return false;
        call.thread.join();
        return true;
    });
    auto done = std::make_shared<std::atomic<bool>>(false);
    m_calls->calls.push_back({std::thread([call = std::move(work), done] {
                                  call();
                                  done->store(true);
                              }),
                              done});
}

void Fleet::refresh()
{
    if (m_refresh)
        start({"aglow", "run", "agent-fleet", "refresh"});
}

void Fleet::report(const std::string& state)
{
    // In a pane, aglow acts on the pane of AFTERGLOW_PANE_ID. Outside one, the report would change the pane
    // that has the focus, so it does not run.
    if (!m_pane.empty())
        start({"aglow", "run", "agent-fleet", "report", state});
}

void Fleet::paneVars(const std::vector<std::pair<std::string, std::string>>& vars)
{
    // In a pane, afterglow acts on the pane of AFTERGLOW_PANE_ID. Outside one, it would change the pane that
    // has the focus, so it does not run.
    if (m_pane.empty() || vars.empty())
        return;
    {
        const std::lock_guard lock(m_calls->varsMutex);
        for (const auto& [name, value] : vars)
            m_calls->vars[name] = cleanText(value, 64);
    }
    // Each call runs on a thread of its own, and two threads have no order. So a call writes what waits when
    // it runs, not what its caller gave: the last value of each variable is the one that stays in the pane.
    start([runner = m_runner, calls = m_calls.get()] {
        const std::lock_guard write(calls->writeMutex);
        std::map<std::string, std::string> waiting;
        {
            const std::lock_guard lock(calls->varsMutex);
            waiting.swap(calls->vars);
        }
        if (waiting.empty())
            return;
        std::vector<std::string> argv = {"afterglow", "ctl", "set-user-var"};
        for (const auto& [name, value] : waiting)
            argv.push_back(name + "=" + value);
        runner(argv);
    });
}

void Fleet::join()
{
    std::vector<Calls::Call> calls;
    {
        const std::lock_guard lock(m_calls->mutex);
        calls.swap(m_calls->calls);
    }
    for (auto& call : calls)
        call.thread.join();
}

} // namespace Nocti
