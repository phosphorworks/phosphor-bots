// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Fleet.h"

#include "Rows.h"
#include "TestGuard.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#if defined(__linux__)
#include <sys/prctl.h>
#elif defined(__FreeBSD__)
#include <sys/procctl.h>
#endif
#include <unistd.h>

namespace Nocti {

namespace {

std::set<std::string>& allowedForTests()
{
    static std::set<std::string> programs;
    return programs;
}

/// The file that starts for @p program. That is the name itself when it has a slash. Else it is the first
/// file with that name that the user may run, of the absolute folders of PATH. Empty when there is none.
std::string programPath(const std::string& program)
{
    if (program.find('/') != std::string::npos)
        return program;
    const char* path = std::getenv("PATH");
    const std::string folders = absoluteFolders(path ? path : "");
    std::string_view rest = folders;
    while (!rest.empty()) {
        const auto colon = rest.find(':');
        const std::string file = std::string(rest.substr(0, colon)) + "/" + program;
        rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
        // A folder with that name is no program.
        struct stat found{};
        if (::access(file.c_str(), X_OK) == 0 && ::stat(file.c_str(), &found) == 0 && S_ISREG(found.st_mode))
            return file;
    }
    return {};
}

} // namespace

std::string absoluteFolders(const std::string& path)
{
    std::string out;
    std::string_view rest = path;
    while (!rest.empty()) {
        const auto colon = rest.find(':');
        const std::string_view folder = rest.substr(0, colon);
        rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
        if (!folder.empty() && folder.front() == '/')
            out += (out.empty() ? "" : ":") + std::string(folder);
    }
    return out;
}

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
    // The file is found here, among the absolute folders of PATH, and not by the system at the start.
    const std::string program = programPath(argv[0]);
    if (Bots::underTest()) {
        // A test gives its own runner. Only the stubs of the test run may start here.
        const std::string problem = Bots::sandboxProblem();
        if (!problem.empty() || (!Bots::programAllowedUnderTest(program) && !allowedForTests().contains(argv[0])))
            Bots::refuseUnderTest("the command " + argv[0] + (argv.size() > 1 ? " " + argv[1] : std::string())
                                  + (problem.empty() ? std::string() : " (" + problem + ")"));
    }
    if (program.empty())
        return std::nullopt;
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
        ::execv(program.c_str(), args.data());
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

ProcessResult runProcess(const ProcessRequest& request)
{
    ProcessResult result;
    if (request.argv.empty())
        return result;
    const std::string program = programPath(request.argv[0]);
    if (Bots::underTest()) {
        const std::string problem = Bots::sandboxProblem();
        if (!problem.empty()
            || (!Bots::programAllowedUnderTest(program) && !allowedForTests().contains(request.argv[0])))
            Bots::refuseUnderTest("the command " + request.argv[0]
                                  + (request.argv.size() > 1 ? " " + request.argv[1] : std::string())
                                  + (problem.empty() ? std::string() : " (" + problem + ")"));
    }
    if (program.empty())
        return result;
    // The input is a file with no name, so that a long prompt never fills a pipe that nobody reads yet.
    const char* folder = std::getenv("TMPDIR");
    std::string name = std::string(folder && *folder ? folder : "/tmp") + "/nocti-input-XXXXXX";
    // Close-on-exec from its start: no other program that this process starts gets the file of the prompt.
    int inputFd = ::mkostemp(name.data(), O_CLOEXEC);
    if (inputFd < 0 && folder && *folder) {
        // TMPDIR can name a folder that is gone.
        name = "/tmp/nocti-input-XXXXXX";
        inputFd = ::mkostemp(name.data(), O_CLOEXEC);
    }
    if (inputFd < 0)
        return result;
    ::unlink(name.c_str());
    bool written = true;
    for (std::size_t done = 0; written && done < request.input.size();) {
        const ssize_t count = ::write(inputFd, request.input.data() + done, request.input.size() - done);
        if (count < 0 && errno == EINTR)
            continue;
        written = count > 0;
        if (written)
            done += std::size_t(count);
    }
    written = written && ::lseek(inputFd, 0, SEEK_SET) == 0;
    int out[2];
    // A second pipe says whether the program started: exec closes it, and a failure writes one byte.
    int started[2];
    if (!written || ::pipe2(out, O_CLOEXEC) != 0) {
        ::close(inputFd);
        return result;
    }
    if (::pipe2(started, O_CLOEXEC) != 0) {
        ::close(out[0]);
        ::close(out[1]);
        ::close(inputFd);
        return result;
    }
    std::vector<char*> args;
    for (const auto& argument : request.argv)
        args.push_back(const_cast<char*>(argument.c_str()));
    args.push_back(nullptr);
    std::vector<char*> environment;
    for (const auto& entry : request.environment)
        environment.push_back(const_cast<char*>(entry.c_str()));
    environment.push_back(nullptr);
    const pid_t self = ::getpid();
    const pid_t child = ::fork();
    if (child < 0) {
        for (const int fd : {out[0], out[1], started[0], started[1]})
            ::close(fd);
        ::close(inputFd);
        return result;
    }
    if (child == 0) {
        // Only async-signal-safe calls from here: the bot has other threads.
        ::setpgid(0, 0);
        // The program does not outlive this process: it is in a group of its own, so a signal to the bot or
        // to the terminal does not reach it, and its time limit is in the parent.
#if defined(__linux__)
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
#elif defined(__FreeBSD__)
        int deathSignal = SIGKILL;
        ::procctl(P_PID, 0, PROC_PDEATHSIG_CTL, &deathSignal);
#endif
        if (::getppid() != self)
            ::_exit(127);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        const int null = ::open("/dev/null", O_WRONLY);
        if (null >= 0) {
            ::dup2(null, STDERR_FILENO);
            if (null > STDERR_FILENO)
                ::close(null);
        }
        ::dup2(inputFd, STDIN_FILENO);
        if (inputFd > STDERR_FILENO)
            ::close(inputFd);
        ::dup2(out[1], STDOUT_FILENO);
        if (request.directory.empty() || ::chdir(request.directory.c_str()) == 0)
            ::execve(program.c_str(), args.data(), environment.data());
        const char failed = 1;
        (void)!::write(started[1], &failed, 1);
        ::_exit(127);
    }
    ::close(out[1]);
    ::close(started[1]);
    ::close(inputFd);
    char failed = 0;
    ssize_t got = 0;
    while ((got = ::read(started[0], &failed, 1)) < 0 && errno == EINTR) { }
    ::close(started[0]);
    result.started = got == 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(request.seconds);
    while (result.started) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
        if (left <= 0 || (request.cancel && request.cancel->load())) {
            result.late = true;
            break;
        }
        // A short wait, so that a stop of the bot ends the program soon.
        pollfd waiting{out[0], POLLIN, 0};
        const int ready = ::poll(&waiting, 1, int(std::min<long long>(left, 200)));
        if (ready < 0 && errno != EINTR) {
            result.late = true;
            break;
        }
        if (ready <= 0)
            continue;
        char buffer[4096];
        const ssize_t count = ::read(out[0], buffer, sizeof buffer);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        if (result.output.size() < (1U << 20))
            result.output.append(buffer, size_t(count));
        else
            result.truncated = true;
    }
    ::close(out[0]);
    // The output ended. A program that closed it and stays gets the rest of its time, and no more.
    int status = 0;
    bool reaped = false;
    while (result.started && !result.late) {
        const pid_t done = ::waitpid(child, &status, WNOHANG);
        if (done == child || (done < 0 && errno != EINTR)) {
            reaped = done == child;
            break;
        }
        if (std::chrono::steady_clock::now() >= end || (request.cancel && request.cancel->load())) {
            result.late = true;
            break;
        }
        ::poll(nullptr, 0, 20);
    }
    if (!reaped) {
        // Also what the program started, by its process group. A program that did not start ended already.
        if (::kill(-child, SIGKILL) != 0)
            ::kill(child, SIGKILL);
        while (::waitpid(child, &status, 0) < 0 && errno == EINTR) { }
    }
    if (result.started && !result.late && reaped && WIFEXITED(status))
        result.status = WEXITSTATUS(status);
    return result;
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
