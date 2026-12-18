// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DirCheck.h"

#include "Files.h"
#include "Fleet.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>
#include <unistd.h>

namespace Nocti {

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

constexpr const char* ManifestFile = ".nocti-umbrella.json";

bool isInside(const fs::path& child, const fs::path& parent)
{
    const fs::path rel = child.lexically_relative(parent);
    return !rel.empty() && *rel.begin() != ".." && *rel.begin() != ".";
}

bool isInsideWorktrees(const fs::path& p)
{
    for (const auto& comp : p)
        if (comp == ".worktrees")
            return true;
    return false;
}

bool isInsideGitCheckout(const fs::path& p)
{
    std::error_code error;
    fs::path cur = p;
    for (;;) {
        if (fs::exists(cur / ".git", error))
            return true;
        if (!cur.has_relative_path() || cur.parent_path() == cur)
            return false;
        cur = cur.parent_path();
    }
}

bool isSinglePathComponent(const std::string& value)
{
    if (value.empty() || value == "." || value == "..")
        return false;
    return value.find('/') == std::string::npos && value.find('\\') == std::string::npos;
}

UmbrellaManifest parseManifest(const fs::path& root, const std::string& text)
{
    UmbrellaManifest manifest;
    manifest.root = root.string();
    manifest.name = root.filename().string();
    manifest.hasManifest = true;
    const Json parsed = Json::parse(text, nullptr, false);
    if (!parsed.is_object()) {
        manifest.error = std::format("invalid {}: expected a JSON object", ManifestFile);
        return manifest;
    }
    if (const auto it = parsed.find("name"); it != parsed.end()) {
        if (!it->is_string() || it->get<std::string>().empty()) {
            manifest.error = std::format("invalid {}: \"name\" must be a non-empty string", ManifestFile);
            return manifest;
        }
        manifest.name = it->get<std::string>();
    }
    if (const auto it = parsed.find("forge"); it != parsed.end() && it->is_string())
        manifest.forge = it->get<std::string>();
    if (const auto it = parsed.find("work_policy"); it != parsed.end()) {
        if (!it->is_string()) {
            manifest.error = std::format("invalid {}: \"work_policy\" must be a string", ManifestFile);
            return manifest;
        }
        const std::string p = it->get<std::string>();
        if (p != "worktree-only" && p != "git-repo" && p != "any-dir") {
            manifest.error = std::format("invalid {}: unrecognized work_policy \"{}\"", ManifestFile, p);
            return manifest;
        }
        manifest.workPolicy = p;
    }
    if (const auto it = parsed.find("worktree_dir"); it != parsed.end()) {
        if (!it->is_string() || !isSinglePathComponent(it->get<std::string>())) {
            manifest.error =
                std::format("invalid {}: \"worktree_dir\" must be a single non-empty path component", ManifestFile);
            return manifest;
        }
        manifest.worktreeDir = it->get<std::string>();
    }
    if (const auto it = parsed.find("allowed_top_checkouts"); it != parsed.end()) {
        if (!it->is_array()) {
            manifest.error = std::format("invalid {}: \"allowed_top_checkouts\" must be an array", ManifestFile);
            return manifest;
        }
        for (const auto& entry : *it) {
            if (!entry.is_string() || !isSinglePathComponent(entry.get<std::string>())) {
                manifest.error = std::format(
                    "invalid {}: \"allowed_top_checkouts\" entries must be single non-empty path components",
                    ManifestFile);
                return manifest;
            }
            manifest.allowedTopCheckouts.push_back(entry.get<std::string>());
        }
    }
    if (const auto it = parsed.find("check_hook"); it != parsed.end()) {
        if (!it->is_string()) {
            manifest.error = std::format("invalid {}: \"check_hook\" must be a string", ManifestFile);
            return manifest;
        }
        manifest.checkHook = it->get<std::string>();
    }
    return manifest;
}

UmbrellaManifest legacyPhosphorWorks(const fs::path& root)
{
    UmbrellaManifest manifest;
    manifest.root = root.string();
    manifest.name = "phosphor-works";
    manifest.workPolicy = "worktree-only";
    manifest.worktreeDir = ".worktrees";
    manifest.allowedTopCheckouts = {"workspace"};
    manifest.hasManifest = false;
    return manifest;
}

/// Loads `.nocti-umbrella.json` at @p root if present (failing closed on read/parse error),
/// else synthesizes legacy phosphor-works policy.
UmbrellaManifest loadAtRoot(const fs::path& root)
{
    std::error_code error;
    const fs::path manifestPath = root / ManifestFile;
    if (fs::exists(manifestPath, error)) {
        if (isInsideWorktrees(root) || isInsideGitCheckout(root)) {
            UmbrellaManifest refused;
            refused.root = root.string();
            refused.hasManifest = true;
            refused.error = std::format("refused {} inside a Git checkout or .worktrees", ManifestFile);
            return refused;
        }
        if (!fs::is_regular_file(manifestPath, error)) {
            UmbrellaManifest bad;
            bad.root = root.string();
            bad.hasManifest = true;
            bad.error = std::format("cannot read {}: not a regular file", ManifestFile);
            return bad;
        }
        const auto text = Bots::readFile(manifestPath.string());
        if (!text) {
            UmbrellaManifest bad;
            bad.root = root.string();
            bad.hasManifest = true;
            bad.error = std::format("cannot read {}", ManifestFile);
            return bad;
        }
        return parseManifest(root, *text);
    }
    return legacyPhosphorWorks(root);
}

std::string firstLine(const std::string& text)
{
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        const auto start = line.find_first_not_of(" \t\r\n");
        if (start != std::string::npos) {
            const auto end = line.find_last_not_of(" \t\r\n");
            return line.substr(start, end - start + 1);
        }
    }
    return {};
}

/// Checks 3-tier setup: checkout, umbrella root, then the parent directory of the umbrella root.
bool hasAgentSetup(const fs::path& checkout, const fs::path& umbrellaRoot, const std::string& agent, std::string& where)
{
    std::error_code error;
    const auto checkTier = [&](const fs::path& dir, const std::string& label) -> bool {
        if (agent == "claude" && fs::is_regular_file(dir / ".claude" / "settings.json", error)) {
            where = label;
            return true;
        }
        if (agent == "agy" && fs::is_directory(dir / ".agents", error)) {
            where = label;
            return true;
        }
        return false;
    };
    if (checkTier(checkout, agent == "claude" ? ".claude/settings.json exists" : ".agents/ exists"))
        return true;
    if (checkTier(umbrellaRoot,
                  agent == "claude" ? "umbrella .claude/settings.json exists" : "umbrella .agents/ exists"))
        return true;
    if (umbrellaRoot.has_parent_path() && umbrellaRoot.parent_path() != umbrellaRoot) {
        const fs::path shared = umbrellaRoot.parent_path();
        if (checkTier(shared, agent == "claude" ? "shared .claude/settings.json exists" : "shared .agents/ exists"))
            return true;
    }
    return false;
}

} // namespace

UmbrellaManifest findUmbrella(const std::string& from, const std::string& root)
{
    if (root.empty() && from.empty())
        return {};
    std::error_code error;
    if (!root.empty()) {
        const fs::path given = fs::weakly_canonical(root, error);
        return error ? UmbrellaManifest{} : loadAtRoot(given);
    }
    fs::path at = fs::weakly_canonical(from, error);
    if (error)
        return {};
    for (;;) {
        const bool untrusted = isInsideWorktrees(at) || isInsideGitCheckout(at);
        if (!untrusted && fs::exists(at / ManifestFile, error))
            return loadAtRoot(at);
        if (!untrusted && fs::is_regular_file(at / "workspace" / "workspace.repos", error))
            return legacyPhosphorWorks(at);
        if (!at.has_relative_path() || at.parent_path() == at)
            return {};
        at = at.parent_path();
    }
}

std::string findWorkRoot(const std::string& from, const std::string& root)
{
    return findUmbrella(from, root).root;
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
    const UmbrellaManifest umbrella = findUmbrella(path.string(), root);
    if (!umbrella.error.empty()) {
        verdict.umbrella = umbrella.name;
        verdict.reason = umbrella.error;
        return verdict;
    }
    if (umbrella.root.empty()) {
        verdict.reason = "outside the phosphor-works folder";
        return verdict;
    }
    const fs::path top(umbrella.root);
    verdict.umbrella = umbrella.name;
    verdict.policy = umbrella.workPolicy;

    const fs::path relative = path.lexically_relative(top);
    const bool inside = !relative.empty() && *relative.begin() != ".." && *relative.begin() != ".";
    const std::string folderName = umbrella.name.empty() ? std::string("phosphor-works") : umbrella.name;
    if (inside)
        verdict.passed.push_back(std::format("inside the {} folder", folderName));

    std::vector<std::string> parts;
    for (const auto& part : relative)
        parts.push_back(part.string());
    if (parts.empty() || parts[0] == ".." || parts[0] == ".") {
        verdict.reason = parts.empty() || parts[0] == "."
            ? std::format("the {} folder itself is no checkout", folderName)
            : std::format("outside the {} folder", folderName);
        return verdict;
    }

    fs::path checkout;
    if (umbrella.workPolicy == "worktree-only") {
        if (parts[0] == umbrella.worktreeDir) {
            if (parts.size() < 3) {
                verdict.reason = std::format("not a worktree of a change set ({}/SET/REPO)", umbrella.worktreeDir);
                return verdict;
            }
            checkout = top / parts[0] / parts[1] / parts[2];
            verdict.kind = "worktree";
            verdict.passed.push_back("a change-set worktree");
        } else if (std::find(umbrella.allowedTopCheckouts.begin(), umbrella.allowedTopCheckouts.end(), parts[0])
                   != umbrella.allowedTopCheckouts.end()) {
            checkout = top / parts[0];
            verdict.kind = parts[0] == "workspace" ? "workspace" : "checkout";
            verdict.passed.push_back(std::format("the {} checkout", parts[0]));
        } else {
            verdict.reason = std::format(
                "the main checkout of {}: work in one repository uses the worktree of its "
                "change set (workspace/tools/change start)",
                parts[0]);
            return verdict;
        }
    } else if (umbrella.workPolicy == "git-repo") {
        // Walk from path up to (but not including) umbrella root looking for .git (dir or worktree file).
        fs::path cursor = path;
        while (isInside(cursor, top)) {
            if (fs::exists(cursor / ".git", error)) {
                checkout = cursor;
                break;
            }
            cursor = cursor.parent_path();
        }
        if (checkout.empty()) {
            verdict.reason = std::format("not a Git repository inside {}", folderName);
            return verdict;
        }
        verdict.kind = fs::is_regular_file(checkout / ".git", error) ? "worktree" : "repo";
        verdict.passed.push_back(verdict.kind == "worktree" ? "a Git worktree" : "a Git repository checkout");
    } else {
        // any-dir
        checkout = top / parts[0];
        verdict.kind = "directory";
        verdict.passed.push_back("a directory in the umbrella");
    }

    verdict.checkout = checkout.string();

    // Optional umbrella check_hook (must resolve inside umbrella root and be executable).
    if (!umbrella.checkHook.empty()) {
        const fs::path hookPath = fs::weakly_canonical(top / umbrella.checkHook, error);
        if (error || !isInside(hookPath, top) || !fs::is_regular_file(hookPath, error)
            || ::access(hookPath.c_str(), X_OK) != 0) {
            verdict.kind.clear();
            verdict.reason = std::format("umbrella check_hook \"{}\" is missing or not executable", umbrella.checkHook);
            return verdict;
        }
        ProcessRequest req;
        req.argv = {hookPath.string(), path.string(), agent, umbrella.root};
        req.directory = umbrella.root;
        if (const char* pathEnv = std::getenv("PATH"); pathEnv && *pathEnv)
            req.environment.push_back(std::string("PATH=") + absoluteFolders(pathEnv));
        req.environment.push_back("NOCTI_CHECK_DIR=" + path.string());
        req.environment.push_back("NOCTI_CHECKOUT_DIR=" + checkout.string());
        req.environment.push_back("NOCTI_UMBRELLA_ROOT=" + umbrella.root);
        req.environment.push_back("NOCTI_AGENT=" + agent);
        req.seconds = 5;
        const ProcessResult res = runProcess(req);
        if (res.late) {
            verdict.kind.clear();
            verdict.reason = "umbrella check_hook timed out";
            return verdict;
        }
        if (!res.started) {
            verdict.kind.clear();
            verdict.reason = "umbrella check_hook could not start";
            return verdict;
        }
        if (res.status != 0) {
            verdict.kind.clear();
            const std::string detail = firstLine(res.output);
            verdict.reason =
                detail.empty() ? std::format("umbrella check_hook failed (status {})", res.status) : detail;
            return verdict;
        }
        std::istringstream lines(res.output);
        for (std::string line; std::getline(lines, line);) {
            const std::string clean = firstLine(line);
            if (!clean.empty())
                verdict.passed.push_back(clean);
        }
    }

    std::string setupPassed;
    if (!hasAgentSetup(checkout, top, agent, setupPassed)) {
        verdict.kind.clear();
        verdict.reason = agent == "claude" ? "no .claude setup" : "no .agents setup";
        return verdict;
    }
    verdict.passed.push_back(setupPassed);
    verdict.ok = true;
    return verdict;
}

} // namespace Nocti
