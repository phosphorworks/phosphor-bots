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
    std::string kind; ///< worktree, workspace, repo or directory, when ok
    std::string checkout; ///< the top of the checkout that holds the directory
    std::string umbrella; ///< the umbrella name (e.g. phosphor-works, example-org), when inside one
    std::string policy; ///< worktree-only, git-repo or any-dir
    /// The checks that passed, in order, for a view.
    std::vector<std::string> passed;
};

/// The policy of a project umbrella, read from `.nocti-umbrella.json` or synthesized from `workspace/workspace.repos`.
struct UmbrellaManifest
{
    std::string name;
    std::string root;
    std::string forge;
    std::string workPolicy = "worktree-only"; ///< worktree-only, git-repo or any-dir
    std::string worktreeDir = ".worktrees";
    std::vector<std::string> allowedTopCheckouts;
    std::string checkHook; ///< optional relative path inside root
    bool hasManifest = false; ///< true when loaded from .nocti-umbrella.json
    std::string error; ///< non-empty when an existing .nocti-umbrella.json failed to parse/validate
};

/// Finds the umbrella manifest for @p from (@p root overrides discovery when non-empty).
/// Walks ancestors looking for `.nocti-umbrella.json`, falling back to `workspace/workspace.repos`.
/// Returns an empty manifest (root.empty()) when none is found.
UmbrellaManifest findUmbrella(const std::string& from, const std::string& root = {});

/// The folder that holds the repositories: @p root when it is given, else the nearest folder above @p from
/// that holds `.nocti-umbrella.json` or `workspace/workspace.repos` and is not the folder of a change set
/// (`.worktrees/SET`). Empty when there is none.
std::string findWorkRoot(const std::string& from, const std::string& root = {});

/// Checks the directory of a task for @p agent ("claude" or "agy") against its umbrella's policy,
/// optional `check_hook`, and 3-tier `.claude`/`.agents` setup (checkout, umbrella, shared projects root).
DirVerdict checkDirectory(const std::string& directory, const std::string& agent, const std::string& root = {});

} // namespace Nocti
