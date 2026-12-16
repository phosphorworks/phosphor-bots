// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Fleet.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <memory>
#include <mutex>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace Nocti {

std::optional<std::string> runCommand(const std::vector<std::string>& argv, int seconds)
{
    if (argv.empty())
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
    const std::lock_guard lock(m_calls->mutex);
    // Join the calls that ended, and only those: a tool's answer never waits for a call that still runs.
    std::erase_if(m_calls->calls, [](Calls::Call& call) {
        if (!call.done->load())
            return false;
        call.thread.join();
        return true;
    });
    auto done = std::make_shared<std::atomic<bool>>(false);
    m_calls->calls.push_back({std::thread([runner = m_runner, argv = std::move(argv), done] {
                                  runner(argv);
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
