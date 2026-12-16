// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestSandbox.h"

#include "TestGuard.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

extern char** environ;

namespace {

std::string& box()
{
    static std::string dir;
    return dir;
}

std::vector<std::string> readCalls(bool take)
{
    const std::string path = box() + "/stubs/calls.log";
    std::vector<std::string> calls;
    std::ifstream file(path);
    for (std::string line; std::getline(file, line);)
        calls.push_back(line);
    if (take) {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    return calls;
}

} // namespace

bool sandboxHides(const std::string& name)
{
    for (const char* prefix : {"NOCTI_", "WISP_", "GLIM_", "AFTERGLOW_", "DISCORD", "BOTS_TEST", "OLLAMA_"})
        if (name.starts_with(prefix))
            return true;
    return name.find("TOKEN") != std::string::npos || name == "WAYLAND_DISPLAY" || name == "DISPLAY"
        || name == "DBUS_SESSION_BUS_ADDRESS" || name == "CLAUDE_CONFIG_DIR";
}

namespace {

class Sandbox : public ::testing::Environment
{
public:
    void SetUp() override
    {
        // In the temporary folder of the system, not in the build tree: a test of the directory check walks up
        // from its folder, and must find no checkout above it. A run that stopped before its end (the guard aborts)
        // left its folder: after a day it goes. Not sooner, because other test processes run beside this one.
        const std::filesystem::path root = std::filesystem::temp_directory_path();
        std::error_code stale;
        for (const auto& entry : std::filesystem::directory_iterator(root, stale)) {
            std::error_code error;
            if (!entry.path().filename().string().starts_with("bots-tests-") || !entry.is_directory(error))
                continue;
            // Another test process can take the folder away in between.
            const auto written = entry.last_write_time(error);
            if (error)
                continue;
            if (std::filesystem::file_time_type::clock::now() - written > std::chrono::hours(24))
                std::filesystem::remove_all(entry.path(), error);
        }
        std::string made = (root / "bots-tests-XXXXXX").string();
        if (!::mkdtemp(made.data())) {
            std::fprintf(stderr, "no temporary folder for the sandbox of the tests\n");
            std::abort();
        }
        box() = made;
        // The script of the manual runs writes the stubs, so both have the same ones.
        const std::string stubs = "sh '" BOTS_SANDBOX_SCRIPT "' --stubs '" + made + "/stubs'";
        if (std::system(stubs.c_str()) != 0) {
            std::fprintf(stderr, "the stub programs of the tests were not written\n");
            std::abort();
        }
        std::vector<std::string> names;
        for (char** entry = environ; *entry; ++entry)
            names.emplace_back(*entry, std::strcspn(*entry, "="));
        for (const auto& name : names)
            if (sandboxHides(name))
                ::unsetenv(name.c_str());
        for (const char* folder : {"home", "run", "state", "config", "cache", "tmp"})
            std::filesystem::create_directories(made + "/" + folder);
        const char* path = std::getenv("PATH");
        ::setenv("PATH", (made + "/stubs:" + (path ? path : "/usr/bin:/bin")).c_str(), 1);
        ::setenv("HOME", (made + "/home").c_str(), 1);
        ::setenv("XDG_RUNTIME_DIR", (made + "/run").c_str(), 1);
        ::setenv("XDG_STATE_HOME", (made + "/state").c_str(), 1);
        ::setenv("XDG_CONFIG_HOME", (made + "/config").c_str(), 1);
        ::setenv("XDG_CACHE_HOME", (made + "/cache").c_str(), 1);
        // The temporary folders of the tests are in the sandbox too, and go with it.
        ::setenv("TMPDIR", (made + "/tmp").c_str(), 1);
        // Places of its own where no Afterglow, display or session bus listens. A program that a test
        // starts finds these, and never the user's by a default.
        ::setenv("AFTERGLOW_SOCKET", (made + "/run/no-afterglow.sock").c_str(), 1);
        ::setenv("WAYLAND_DISPLAY", (made + "/run/no-wayland").c_str(), 1);
        ::setenv("DBUS_SESSION_BUS_ADDRESS", ("unix:path=" + made + "/run/no-bus").c_str(), 1);
        ::setenv("BOTS_TEST_STUBS", (made + "/stubs").c_str(), 1);
        ::setenv("BOTS_TEST", "1", 1);
        // A sandbox that is not whole stops the run before the first test.
        if (const std::string problem = Bots::sandboxProblem(); !problem.empty()) {
            std::fprintf(stderr, "%s\n", problem.c_str());
            std::abort();
        }
    }
    void TearDown() override
    {
        // A call that no test took is a test that reached for a program of the user.
        const auto calls = readCalls(false);
        std::string all;
        for (const auto& call : calls)
            all += "\n  " + call;
        EXPECT_TRUE(calls.empty()) << "a test started these programs and did not expect them:" << all;
        std::error_code error;
        std::filesystem::remove_all(box(), error);
    }
};

// gtest_main runs the tests: the environment registers itself before main.
[[maybe_unused]] const ::testing::Environment* const registered = ::testing::AddGlobalTestEnvironment(new Sandbox);

} // namespace

std::vector<std::string> takeStubCalls()
{
    return readCalls(true);
}

const std::string& sandboxDir()
{
    return box();
}
