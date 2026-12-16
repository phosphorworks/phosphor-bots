// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestGuard.h"

#include "Settings.h"

#include <cstdio>
#include <cstdlib>

#include <sys/resource.h>

namespace Bots {

namespace {

std::string variable(const char* name)
{
    const char* value = std::getenv(name);
    return value ? value : "";
}

} // namespace

bool underTest()
{
    // Any value is the marker: a run with BOTS_TEST=true is no run without the guard.
    return !variable("BOTS_TEST").empty();
}

std::string sandboxProblem()
{
    if (!underTest())
        return {};
    for (const char* name : {"HOME", "XDG_STATE_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "AFTERGLOW_SOCKET",
                             "WAYLAND_DISPLAY", "BOTS_TEST_STUBS"})
        if (variable(name).empty())
            return std::string("the sandbox of the test run has no ") + name;
    const std::string stubs = variable("BOTS_TEST_STUBS");
    if (stubs.front() != '/' || !variable("PATH").starts_with(stubs + ":"))
        return "the stub programs of the test run are not first on PATH";
    // Where the user's Afterglow and display would be: a place in the folder of the sandbox, which holds the
    // stubs. HOME and the folders of the state and the settings can be another temporary folder of a test.
    const std::string box = stubs.substr(0, stubs.rfind('/') + 1);
    for (const char* name : {"XDG_RUNTIME_DIR", "AFTERGLOW_SOCKET", "WAYLAND_DISPLAY"})
        if (!variable(name).starts_with(box))
            return std::string(name) + " is not in the sandbox of the test run";
    return {};
}

bool urlAllowedUnderTest(const std::string& url)
{
    if (!underTest())
        return true;
    if (!sandboxProblem().empty())
        return false;
    // A prefix ends where a part of the address ends: "http://127.0.0.1:11434" does not let port 114345 through.
    for (const auto& prefix : words(variable("BOTS_TEST_ALLOW_URLS")))
        if (url.starts_with(prefix)
            && (prefix.ends_with('/') || url.size() == prefix.size() || url[prefix.size()] == '/'
                || url[prefix.size()] == '?'))
            return true;
    return false;
}

bool programAllowedUnderTest(const std::string& path)
{
    if (!underTest())
        return true;
    if (!sandboxProblem().empty())
        return false;
    const std::string stubs = variable("BOTS_TEST_STUBS");
    return !stubs.empty() && stubs.front() == '/' && path.starts_with(stubs + "/")
        && path.find('/', stubs.size() + 1) == std::string::npos;
}

void refuseUnderTest(const std::string& what)
{
    std::fprintf(stderr, "BOTS_TEST: refused %s\n", what.c_str());
    std::fflush(stderr);
    // The message says what happened: a core file of the test adds nothing.
    const rlimit none{0, 0};
    ::setrlimit(RLIMIT_CORE, &none);
    std::abort();
}

} // namespace Bots
