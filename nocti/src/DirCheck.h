// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

namespace Nocti {

/// Whether a bot may work in a directory.
struct DirVerdict
{
    bool ok = false;
    std::string reason; ///< why not, in a few words ("no .claude setup"); empty when ok
    std::string kind; ///< worktree (of a change set) or workspace, when ok
    std::string checkout; ///< the top of the checkout that holds the directory
    /// The checks that passed, in order, for a view: "inside the phosphor-works folder", "a change-set
    /// worktree" or "the workspace checkout", ".claude/settings.json exists" or ".agents/ exists".
    std::vector<std::string> passed;
};

/// The folder that holds the repositories: @p root when it is given, else the nearest folder above @p from
/// that holds `workspace/workspace.repos` and is not the folder of a change set (`.worktrees/SET`, which holds
/// the workspace worktree of the set). Empty when there is none.
std::string findWorkRoot(const std::string& from, const std::string& root = {});

/// Checks the directory of a task for @p agent ("claude" or "agy"):
///  - it is inside the folder that holds the repositories (@p root, else findWorkRoot of the directory);
///  - it is a worktree of a change set (`.worktrees/<set>/<repo>`), for work in one repository, or the
///    `workspace` checkout, for work across repositories or on the tooling. The main checkout of another
///    repository fails: every session shares it;
///  - its checkout has `.claude/settings.json` for Claude Code, or `.agents/` for agy.
DirVerdict checkDirectory(const std::string& directory, const std::string& agent, const std::string& root = {});

} // namespace Nocti
