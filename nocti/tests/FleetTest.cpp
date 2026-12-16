// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Fleet.h"

#include "Http.h"
#include "TestGuard.h"
#include "TestSandbox.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

#include <gtest/gtest.h>

#include <mutex>

using namespace Nocti;

namespace {

/// Keeps the command lines that a Fleet would start.
struct Recorder
{
    std::mutex mutex;
    std::vector<std::vector<std::string>> calls;

    CommandRunner runner()
    {
        return [this](const std::vector<std::string>& argv) -> std::optional<std::string> {
            const std::lock_guard lock(mutex);
            calls.push_back(argv);
            return std::nullopt; // a failure, which the Fleet ignores
        };
    }
};

} // namespace

TEST(Fleet, ARefreshRunsTheCommandOfAgentFleet)
{
    Recorder recorder;
    Fleet fleet(true, "", recorder.runner());
    fleet.refresh();
    fleet.join();
    ASSERT_EQ(recorder.calls.size(), 1U);
    EXPECT_EQ(recorder.calls[0], (std::vector<std::string>{"aglow", "run", "agent-fleet", "refresh"}));
}

TEST(Fleet, NoRefreshWhenTheSettingIsOff)
{
    Recorder recorder;
    Fleet fleet(false, "7", recorder.runner());
    fleet.refresh();
    fleet.join();
    EXPECT_TRUE(recorder.calls.empty());
}

TEST(Fleet, AReportGoesOnlyFromAPane)
{
    Recorder recorder;
    {
        Fleet outside(true, "", recorder.runner());
        outside.report("working");
    }
    EXPECT_TRUE(recorder.calls.empty());
    {
        Fleet inPane(false, "7", recorder.runner());
        inPane.report("idle");
    }
    ASSERT_EQ(recorder.calls.size(), 1U);
    EXPECT_EQ(recorder.calls[0], (std::vector<std::string>{"aglow", "run", "agent-fleet", "report", "idle"}));
}

TEST(Fleet, ThePaneVariablesGoOnlyFromAPane)
{
    Recorder recorder;
    {
        Fleet outside(true, "", recorder.runner());
        outside.paneVars({{"agent_x_task", "T-41"}});
    }
    EXPECT_TRUE(recorder.calls.empty());
    {
        Fleet inPane(false, "7", recorder.runner());
        inPane.paneVars({});
        // A value is one clean line of 64 bytes at most, and an empty value takes the field away.
        inPane.paneVars({{"agent_x_account", "claude-1"},
                         {"agent_x_route", "small\nby \x1b[31mmodel"},
                         {"agent_x_task", ""},
                         {"agent_x_long", std::string(100, 'x')}});
    }
    ASSERT_EQ(recorder.calls.size(), 1U);
    EXPECT_EQ(recorder.calls[0],
              (std::vector<std::string>{"afterglow", "ctl", "set-user-var", "agent_x_account=claude-1",
                                        "agent_x_long=" + std::string(61, 'x') + "…",
                                        "agent_x_route=small by  [31mmodel", "agent_x_task="}));
}

TEST(Fleet, TheLastValueOfAPaneVariableStays)
{
    // The calls run on threads with no order. Whatever the order, the last command line that names a
    // variable has the value of the last call.
    for (int round = 0; round < 20; ++round) {
        Recorder recorder;
        {
            Fleet fleet(false, "7", recorder.runner());
            fleet.paneVars({{"agent_x_task", "T-1"}});
            fleet.paneVars({{"agent_x_task", "T-2"}, {"agent_x_route", "small"}});
            fleet.paneVars({{"agent_x_task", ""}});
        }
        std::map<std::string, std::string> last;
        for (const auto& call : recorder.calls)
            for (std::size_t i = 3; i < call.size(); ++i)
                last[call[i].substr(0, call[i].find('='))] = call[i].substr(call[i].find('=') + 1);
        EXPECT_EQ(last["agent_x_task"], "");
        EXPECT_EQ(last["agent_x_route"], "small");
    }
}

TEST(Fleet, ManyCallsAllRun)
{
    Recorder recorder;
    Fleet fleet(true, "", recorder.runner());
    for (int i = 0; i < 50; ++i)
        fleet.refresh();
    fleet.join();
    EXPECT_EQ(recorder.calls.size(), 50U);
}

TEST(Fleet, RunCommandGivesTheOutputOrNothing)
{
    // Under the marker of the tests, the real runner starts only what a test names here.
    const AllowCommandsUnderTest allowed({"sh", "/nonexistent/program"});
    EXPECT_EQ(runCommand({"sh", "-c", "echo hello"}), "hello\n");
    EXPECT_FALSE(runCommand({"sh", "-c", "echo no; exit 3"}));
    EXPECT_FALSE(runCommand({"/nonexistent/program"}));
    EXPECT_FALSE(runCommand({}));
    // A command that takes too long is stopped. Its own output so far is dropped.
    EXPECT_FALSE(runCommand({"sh", "-c", "echo early; sleep 30"}, 1));
    // No terminal input reaches it.
    EXPECT_EQ(runCommand({"sh", "-c", "cat; echo end"}), "end\n");
}

// The guard of the tests (TestGuard.h, TestSandbox.cpp): a test that forgot its own runner or transport never
// reaches a program, a bot or an account of the user.

TEST(TestGuardDeathTest, TheRealRunnerRefusesAProgramThatIsNoStub)
{
    EXPECT_DEATH(runCommand({"true"}), "BOTS_TEST: refused the command true");
    EXPECT_DEATH(runCommand({"/usr/bin/env", "afterglow", "mux", "ls"}),
                 "BOTS_TEST: refused the command /usr/bin/env afterglow");
    // What a test let through is refused again after that test.
    {
        const AllowCommandsUnderTest allowed({"sh"});
    }
    EXPECT_DEATH(runCommand({"sh", "-c", "true"}), "BOTS_TEST: refused the command sh");
    // A program that PATH does not have is refused too, and not tried.
    EXPECT_DEATH(runCommand({"no-such-program-of-the-tests"}), "BOTS_TEST: refused the command");
}

TEST(TestGuard, AStubStartsRecordsItsCallAndFails)
{
    for (const char* program :
         {"aglow", "afterglow", "agy", "claude", "gh", "git", "ollama", "systemctl", "systemd-run"})
        EXPECT_FALSE(runCommand({program, "one", "two words"})) << program;
    EXPECT_EQ(
        takeStubCalls(),
        (std::vector<std::string>{"aglow one two words", "afterglow one two words", "agy one two words",
                                  "claude one two words", "gh one two words", "git one two words",
                                  "ollama one two words", "systemctl one two words", "systemd-run one two words"}));
    EXPECT_TRUE(takeStubCalls().empty());
}

TEST(TestGuardDeathTest, TheRealTransportRefusesARequest)
{
    Bots::HttpRequest request;
    request.method = "POST";
    request.url = "https://discord.com/api/v10/channels/1/messages?secret=1";
    // The refusal names the method and the host only: a path can hold a token.
    EXPECT_DEATH(Bots::makeCurlTransport()(request), "BOTS_TEST: refused the HTTP request POST https://discord.com\n");
    request.url = "http://127.0.0.1:11434/api/generate";
    EXPECT_DEATH(Bots::makeCurlTransport()(request), "BOTS_TEST: refused the HTTP request");
}

TEST(TestGuard, OnlyTheNamedAddressesAndTheStubFolderPass)
{
    ASSERT_TRUE(Bots::underTest());
    // Any value is the marker.
    ::setenv("BOTS_TEST", "true", 1);
    EXPECT_TRUE(Bots::underTest());
    ::setenv("BOTS_TEST", "1", 1);
    EXPECT_FALSE(Bots::urlAllowedUnderTest("http://127.0.0.1:11434/api/generate"));
    ::setenv("BOTS_TEST_ALLOW_URLS", "http://127.0.0.1:11434/,http://localhost:1/", 1);
    EXPECT_TRUE(Bots::urlAllowedUnderTest("http://127.0.0.1:11434/api/generate"));
    EXPECT_FALSE(Bots::urlAllowedUnderTest("http://127.0.0.1:114340/api/generate"));
    // A prefix with no slash at its end still ends at a part of the address.
    ::setenv("BOTS_TEST_ALLOW_URLS", "http://127.0.0.1:11434", 1);
    EXPECT_TRUE(Bots::urlAllowedUnderTest("http://127.0.0.1:11434/api/generate"));
    EXPECT_TRUE(Bots::urlAllowedUnderTest("http://127.0.0.1:11434?x=1"));
    EXPECT_FALSE(Bots::urlAllowedUnderTest("http://127.0.0.1:114340/api/generate"));
    EXPECT_FALSE(Bots::urlAllowedUnderTest("https://discord.com/api/v10/gateway"));
    ::unsetenv("BOTS_TEST_ALLOW_URLS");
    const std::string stubs = sandboxDir() + "/stubs";
    EXPECT_TRUE(Bots::programAllowedUnderTest(stubs + "/aglow"));
    EXPECT_FALSE(Bots::programAllowedUnderTest(stubs + "/../aglow"));
    EXPECT_FALSE(Bots::programAllowedUnderTest(stubs + "x/aglow"));
    EXPECT_FALSE(Bots::programAllowedUnderTest("/usr/bin/aglow"));
    EXPECT_FALSE(Bots::programAllowedUnderTest(""));
}

TEST(TestGuard, TheSandboxHidesTheEnvironmentOfTheUser)
{
    const std::string box = sandboxDir();
    ASSERT_FALSE(box.empty());
    for (const auto& [name, folder] : {std::pair{"HOME", "/home"},
                                       {"XDG_RUNTIME_DIR", "/run"},
                                       {"XDG_STATE_HOME", "/state"},
                                       {"XDG_CONFIG_HOME", "/config"}})
        EXPECT_EQ(std::string(std::getenv(name) ? std::getenv(name) : ""), box + folder) << name;
    // Where the user's Afterglow, display and session bus would be: places of the sandbox where nothing listens.
    for (const auto& [name, start] :
         {std::pair{"AFTERGLOW_SOCKET", ""}, {"WAYLAND_DISPLAY", ""}, {"DBUS_SESSION_BUS_ADDRESS", "unix:path="}}) {
        const std::string value = std::getenv(name) ? std::getenv(name) : "";
        ASSERT_TRUE(value.starts_with(start + box + "/run/")) << name << "=" << value;
        EXPECT_FALSE(std::filesystem::exists(value.substr(std::string(start).size()))) << name;
    }
    // The names that the sandbox takes away. The test binary sets some of them again, to places of its own.
    for (const char* name :
         {"AFTERGLOW_SOCKET", "AFTERGLOW_PANE_ID", "AFTERGLOW_SESSION", "WAYLAND_DISPLAY", "DISPLAY",
          "DBUS_SESSION_BUS_ADDRESS", "NOCTI_ACTIVE", "NOCTI_TASKS_DB", "NOCTI_TOKEN", "WISP_TOKEN", "GLIM_FILES_DIR",
          "DISCORD_TOKEN", "GH_TOKEN", "GITHUB_TOKEN", "CLAUDE_CONFIG_DIR", "OLLAMA_HOST", "BOTS_TEST_ALLOW_URLS"})
        EXPECT_TRUE(sandboxHides(name)) << name;
    for (const char* name : {"PATH", "HOME", "LANG", "TMPDIR", "XDG_RUNTIME_DIR"})
        EXPECT_FALSE(sandboxHides(name)) << name;
    for (const char* name : {"AFTERGLOW_PANE_ID", "DISPLAY", "NOCTI_TASKS_DB", "GH_TOKEN", "CLAUDE_CONFIG_DIR"})
        EXPECT_EQ(std::getenv(name), nullptr) << name;
    // The temporary folders of the tests are in the sandbox.
    EXPECT_TRUE(std::filesystem::temp_directory_path().string().starts_with(box + "/")) << box;
    EXPECT_TRUE(std::string(std::getenv("PATH")).starts_with(box + "/stubs:"));
    EXPECT_EQ(Bots::sandboxProblem(), "");
}

TEST(TestGuard, TheTestBinaryTakesTheVariablesOfTheUserAway)
{
    // This binary again, with variables as a pane of the user's Afterglow has them. The check of the test
    // above then runs against them.
    const std::string out = sandboxDir() + "/again.txt";
    const std::string command =
        "env -u GTEST_TOTAL_SHARDS -u GTEST_SHARD_INDEX AFTERGLOW_SOCKET=/poison/afterglow.sock "
        "AFTERGLOW_PANE_ID=7 WAYLAND_DISPLAY=poison-0 DISPLAY=:9 NOCTI_TASKS_DB=/poison/tasks.db GH_TOKEN=poison "
        "CLAUDE_CONFIG_DIR=/poison XDG_RUNTIME_DIR=/poison/run HOME=/poison/home '" BOTS_TEST_BINARY
        "' --gtest_filter=TestGuard.TheSandboxHidesTheEnvironmentOfTheUser >'"
        + out + "' 2>&1";
    const int status = std::system(command.c_str());
    std::ifstream file(out);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_EQ(status, 0) << text;
    // The test ran: a filter that names no test ends with 0 too.
    EXPECT_NE(text.find("[  PASSED  ] 1 test"), std::string::npos) << text;
}

TEST(TestGuard, TheSandboxScriptGivesACommandTheSameSandbox)
{
    // The script of the manual runs, with variables of the user that must not reach the command.
    const std::string out = sandboxDir() + "/script-env.txt";
    const std::string command =
        "env AFTERGLOW_SOCKET=/poison/afterglow.sock AFTERGLOW_PANE_ID=7 WAYLAND_DISPLAY=poison-0 DISPLAY=:9 "
        "DBUS_SESSION_BUS_ADDRESS=unix:path=/poison/bus NOCTI_TASKS_DB=/poison/tasks.db NOCTI_TOKEN=poison "
        "WISP_TOKEN=poison WISP_GUILD=poison GLIM_FILES_DIR=/poison GH_TOKEN=poison DISCORD_TOKEN=poison "
        "DISCORD_GUILD=poison CLAUDE_CONFIG_DIR=/poison "
        "OLLAMA_HOST=poison BOTS_TEST_ALLOW_URLS=https://poison/ BOTS_SANDBOX_OLLAMA=0 "
        "sh '" BOTS_SANDBOX_SCRIPT "' env >'"
        + out + "'";
    ASSERT_EQ(std::system(command.c_str()), 0);
    std::map<std::string, std::string> variables;
    std::ifstream file(out);
    // A line that starts with no name is the next line of a value with more lines.
    const auto isName = [](const std::string& name) {
        return !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0]))
            && std::all_of(name.begin(), name.end(), [](char c) {
                   return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
               });
    };
    for (std::string line; std::getline(file, line);)
        if (const auto equals = line.find('='); equals != std::string::npos && isName(line.substr(0, equals)))
            variables[line.substr(0, equals)] = line.substr(equals + 1);
    ASSERT_FALSE(variables.empty());
    for (const auto& [name, value] : variables) {
        EXPECT_EQ(value.find("poison"), std::string::npos) << name << "=" << value;
        // What the script keeps of the names that the sandbox hides, it set itself.
        if (sandboxHides(name)) {
            EXPECT_TRUE(name == "AFTERGLOW_SOCKET" || name == "WAYLAND_DISPLAY" || name == "DBUS_SESSION_BUS_ADDRESS"
                        || name.starts_with("BOTS_TEST"))
                << name;
        }
    }
    const std::string home = variables["HOME"];
    ASSERT_TRUE(home.ends_with("/home")) << home;
    const std::string made = home.substr(0, home.size() - 5);
    EXPECT_EQ(variables["XDG_RUNTIME_DIR"], made + "/run");
    EXPECT_EQ(variables["XDG_STATE_HOME"], made + "/state");
    EXPECT_EQ(variables["XDG_CONFIG_HOME"], made + "/config");
    EXPECT_EQ(variables["XDG_CACHE_HOME"], made + "/cache");
    EXPECT_EQ(variables["TMPDIR"], made + "/tmp");
    EXPECT_EQ(variables["DBUS_SESSION_BUS_ADDRESS"], "unix:path=" + made + "/run/no-bus");
    EXPECT_EQ(variables["AFTERGLOW_SOCKET"], made + "/run/no-afterglow.sock");
    EXPECT_EQ(variables["WAYLAND_DISPLAY"], made + "/run/no-wayland");
    EXPECT_EQ(variables["BOTS_TEST"], "1");
    ASSERT_TRUE(variables.contains("BOTS_TEST_ALLOW_URLS"));
    EXPECT_EQ(variables["BOTS_TEST_ALLOW_URLS"], "");
    EXPECT_TRUE(variables["PATH"].starts_with(made + "/stubs:")) << variables["PATH"];
    // The folder of the script goes when the command ends.
    EXPECT_FALSE(std::filesystem::exists(made));
}

TEST(TestGuardDeathTest, ASandboxThatIsNotWholeStopsEveryCallOutside)
{
    // Each variable that a program would fall back from to the user's files, Afterglow or display.
    for (const char* name :
         {"HOME", "XDG_STATE_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "AFTERGLOW_SOCKET", "WAYLAND_DISPLAY"}) {
        const std::string kept = std::getenv(name);
        ::unsetenv(name);
        EXPECT_EQ(Bots::sandboxProblem(), std::string("the sandbox of the test run has no ") + name);
        // Also a stub, and also an address that the run lets through.
        EXPECT_DEATH(runCommand({"aglow", "run", "agent-fleet", "refresh"}), "BOTS_TEST: refused the command aglow");
        ::setenv("BOTS_TEST_ALLOW_URLS", "http://127.0.0.1:11434/", 1);
        EXPECT_FALSE(Bots::urlAllowedUnderTest("http://127.0.0.1:11434/api/generate"));
        ::unsetenv("BOTS_TEST_ALLOW_URLS");
        ::setenv(name, kept.c_str(), 1);
    }
    const std::string path = std::getenv("PATH");
    ::setenv("PATH", "/usr/bin:/bin", 1);
    EXPECT_EQ(Bots::sandboxProblem(), "the stub programs of the test run are not first on PATH");
    ::setenv("PATH", path.c_str(), 1);
    EXPECT_EQ(Bots::sandboxProblem(), "");
    // A variable that names a place of the user is a problem too.
    for (const char* name : {"XDG_RUNTIME_DIR", "AFTERGLOW_SOCKET", "WAYLAND_DISPLAY"}) {
        const std::string kept = std::getenv(name);
        ::setenv(name, "/run/user/1000/place-of-the-user", 1);
        EXPECT_EQ(Bots::sandboxProblem(), std::string(name) + " is not in the sandbox of the test run");
        EXPECT_DEATH(runCommand({"aglow", "run", "agent-fleet", "refresh"}), "is not in the sandbox");
        ::setenv(name, kept.c_str(), 1);
    }
    EXPECT_TRUE(takeStubCalls().empty());
}
