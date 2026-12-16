// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>

namespace Bots {

/// The guard of a test run. A test binary and the sandbox script of a bot set BOTS_TEST=1. Under that
/// marker, the code that reaches outside the process refuses to run: the HTTP transport of libcurl, the
/// connection to Discord's gateway, and a command runner that starts a program of the user. A test that forgot to give
/// its own transport or runner then stops with the name of the call, and never reaches the user's programs, bots or
/// accounts.

/// Whether BOTS_TEST is set to a value.
bool underTest();

/// What the sandbox of the test run lacks; empty when it is whole or when BOTS_TEST is not set. A whole
/// sandbox has HOME, XDG_STATE_HOME, XDG_CONFIG_HOME, XDG_RUNTIME_DIR, AFTERGLOW_SOCKET and WAYLAND_DISPLAY
/// set, the last three to places in the folder that holds the stubs, and the folder of BOTS_TEST_STUBS first
/// on PATH. With a variable not set, a program that a test starts would find the user's files, Afterglow or
/// display by the default. A request and a command stop on what this returns.
std::string sandboxProblem();

/// Whether a request to @p url may go under the marker: it starts with one of the prefixes of
/// BOTS_TEST_ALLOW_URLS (separated by commas), up to the end of a part of the address. Without the marker,
/// every request may go.
bool urlAllowedUnderTest(const std::string& url);

/// Whether the program @p path (an absolute path, as the system resolved it) may start under the marker:
/// it is in the folder that BOTS_TEST_STUBS names. Without the marker, every program may start.
bool programAllowedUnderTest(const std::string& path);

/// Writes "BOTS_TEST: refused WHAT" to standard error and aborts the process.
[[noreturn]] void refuseUnderTest(const std::string& what);

} // namespace Bots
