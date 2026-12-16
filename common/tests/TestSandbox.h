// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

// The sandbox of a test binary (TestSandbox.cpp), which every test binary of the repository links: a HOME
// and XDG folders of its own, no variable of a bot, of the user's Afterglow or of a token, an
// AFTERGLOW_SOCKET, a WAYLAND_DISPLAY and a session bus address where nothing listens, BOTS_TEST=1, and stub
// programs first on PATH for aglow, afterglow, agy, claude, gh, git, ollama, systemctl and systemd-run. A sandbox that
// is not whole stops the run before the first test. A test that leaves a call of a stub fails the run.

/// The calls that the stubs got since the last take ("aglow run agent-fleet refresh"), for a test that
/// expects them. It takes them away, so the test does not fail for them.
std::vector<std::string> takeStubCalls();

/// Whether the sandbox takes the variable @p name away from a test: a setting of a bot, the address of the
/// user's Afterglow, display or session bus, a token, or the configuration directory of an AI account. The
/// script sandbox.sh has a list of its own with the same names, and a test of the script checks each kind.
bool sandboxHides(const std::string& name);

/// The folder of the sandbox.
const std::string& sandboxDir();
