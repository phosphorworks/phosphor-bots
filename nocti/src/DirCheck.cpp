// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DirCheck.h"

#include <filesystem>
#include <format>
#include <vector>

namespace Nocti {

namespace fs = std::filesystem;

std::string findWorkRoot(const std::string& from, const std::string& root)
{
    std::error_code error;
    if (!root.empty()) {
        const fs::path given = fs::weakly_canonical(root, error);
        return error ? std::string() : given.string();
    }
    fs::path at = fs::weakly_canonical(from, error);
    if (error)
        return {};
    for (;;) {
        // The workspace worktree of a change set (.worktrees/SET/workspace) has the manifest too: the folder
        // of a set is not the folder of the repositories.
        const bool set = at.has_parent_path() && at.parent_path().filename() == ".worktrees";
        if (!set && fs::is_regular_file(at / "workspace" / "workspace.repos", error))
            return at.string();
        if (!at.has_relative_path())
            return {};
        at = at.parent_path();
    }
}

DirVerdict checkDirectory(const std::string& directory, const std::string& agent, const std::string& root)
{
    DirVerdict verdict;
    if (agent != "claude" && agent != "agy") {
        verdict.reason = std::format("\"{}\" is not claude or agy", agent);
        return verdict;
    }
    if (directory.empty()) {
        verdict.reason = "the task names no directory";
        return verdict;
    }
    std::error_code error;
    const fs::path path = fs::canonical(directory, error);
    if (error || !fs::is_directory(path, error)) {
        verdict.reason = "no such directory";
        return verdict;
    }
    const std::string top = findWorkRoot(path.string(), root);
    if (top.empty()) {
        verdict.reason = "outside the phosphor-works folder";
        return verdict;
    }
    const fs::path relative = path.lexically_relative(top);
    const bool inside = !relative.empty() && *relative.begin() != ".." && *relative.begin() != ".";
    if (inside)
        verdict.passed.push_back("inside the phosphor-works folder");
    std::vector<std::string> parts;
    for (const auto& part : relative)
        parts.push_back(part.string());
    if (parts.empty() || parts[0] == ".." || parts[0] == ".") {
        verdict.reason = parts.empty() || parts[0] == "." ? "the phosphor-works folder itself is no checkout"
                                                          : "outside the phosphor-works folder";
        return verdict;
    }
    fs::path checkout;
    if (parts[0] == ".worktrees") {
        if (parts.size() < 3) {
            verdict.reason = "not a worktree of a change set (.worktrees/SET/REPO)";
            return verdict;
        }
        checkout = fs::path(top) / parts[0] / parts[1] / parts[2];
        verdict.kind = "worktree";
        verdict.passed.push_back("a change-set worktree");
    } else if (parts[0] == "workspace") {
        checkout = fs::path(top) / "workspace";
        verdict.kind = "workspace";
        verdict.passed.push_back("the workspace checkout");
    } else {
        verdict.reason = std::format(
            "the main checkout of {}: work in one repository uses the worktree of its "
            "change set (workspace/tools/change start)",
            parts[0]);
        return verdict;
    }
    verdict.checkout = checkout.string();
    if (agent == "claude" && !fs::is_regular_file(checkout / ".claude" / "settings.json", error)) {
        verdict.kind.clear();
        verdict.reason = "no .claude setup";
        return verdict;
    }
    if (agent == "agy" && !fs::is_directory(checkout / ".agents", error)) {
        verdict.kind.clear();
        verdict.reason = "no .agents setup";
        return verdict;
    }
    verdict.passed.push_back(agent == "claude" ? ".claude/settings.json exists" : ".agents/ exists");
    verdict.ok = true;
    return verdict;
}

} // namespace Nocti
