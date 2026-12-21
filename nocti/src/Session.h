// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Nocti {

/// How the parent session starts one bot: whether it loads Claude Code's
/// channel, whether it activates the bot for pull/task mode (Antigravity or
/// Claude Code without --channels), and which harness started it ("claude",
/// "agy", or empty when unknown).
struct SessionActivation
{
    bool channel = true;
    bool pull = false;
    std::string harness;
};

/// Whether the Claude Code session whose command line is @p args loads the bot
/// @p bot as a channel: `server:BOT` after `--channels` or
/// `--dangerously-load-development-channels`. Claude Code tells an MCP server
/// nothing of it, so its command line is all there is. True when @p args is
/// not Claude Code's, or empty: then nothing is known, and the bot behaves as
/// before.
bool loadsChannel(const std::vector<std::string>& args, const std::string& bot);

/// Decides whether the parent session activates @p bot from its command line
/// (@p args), the process NOCTI_ACTIVE variable (@p activeEnv) and the
/// --active flag (@p forceActive).
SessionActivation detectSession(const std::vector<std::string>& args, const std::string& bot,
                                const std::string& activeEnv = {}, bool forceActive = false);

/// The command line of this process's parent (Linux, /proc); empty when it
/// cannot be read.
std::vector<std::string> parentArgs();

/// Whether @p roleEnv (NOCTI_ROLE) or @p taskEnv (NOCTI_TASK_ID) marks an auto-spawned worker session.
bool isWorkerSession(std::string_view roleEnv, std::string_view taskEnv);

/// Returns the refusal reason for task tools, or empty when allowed. When @p active and @p workerSession are
/// both true, task tools access the shared task list while Discord stays single-owner. Otherwise @p botRefusal
/// applies unchanged.
std::string taskToolRefusal(bool active, bool workerSession, std::string_view botRefusal);

} // namespace Nocti
