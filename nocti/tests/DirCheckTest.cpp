// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DirCheck.h"

#include "Fleet.h"
#include "TestDir.h"

#include <algorithm>

#include <gtest/gtest.h>

using namespace Nocti;

namespace {

/// A folder of repositories: workspace with its manifest, a main checkout and a worktree of a change set.
struct Tree : TestDir
{
    Tree()
        : TestDir("dircheck")
    {
        write("pw/workspace/workspace.repos", "repositories:\n");
        write("pw/workspace/.claude/settings.json", "{}");
        dir("pw/workspace/.agents");
        write("pw/Afterglow/.claude/settings.json", "{}");
        dir("pw/Afterglow/.agents");
        write("pw/.worktrees/fix-x/Afterglow/.claude/settings.json", "{}");
        dir("pw/.worktrees/fix-x/Afterglow/.agents");
        dir("pw/.worktrees/fix-x/Afterglow/docs");
        dir("pw/.worktrees/bare/Afterglow/src");
        dir("elsewhere/project");
    }
    DirVerdict check(const std::string& relative, const std::string& agent = "claude") const
    {
        return checkDirectory((path / relative).string(), agent);
    }
};

} // namespace

TEST(DirCheck, AWorktreeOfAChangeSetPasses)
{
    const Tree tree;
    const DirVerdict verdict = tree.check("pw/.worktrees/fix-x/Afterglow");
    EXPECT_TRUE(verdict.ok) << verdict.reason;
    EXPECT_EQ(verdict.kind, "worktree");
    // A folder inside the worktree is checked by its checkout.
    const DirVerdict inside = tree.check("pw/.worktrees/fix-x/Afterglow/docs", "agy");
    EXPECT_TRUE(inside.ok) << inside.reason;
    EXPECT_EQ(inside.checkout, std::filesystem::canonical(tree.path / "pw/.worktrees/fix-x/Afterglow").string());
}

TEST(DirCheck, AVerdictThatPassesNamesEachCheck)
{
    const Tree tree;
    EXPECT_EQ(tree.check("pw/.worktrees/fix-x/Afterglow").passed,
              (std::vector<std::string>{"inside the phosphor-works folder", "a change-set worktree",
                                        ".claude/settings.json exists"}));
    EXPECT_EQ(
        tree.check("pw/workspace", "agy").passed,
        (std::vector<std::string>{"inside the phosphor-works folder", "the workspace checkout", ".agents/ exists"}));
}

TEST(DirCheck, ASetWithAWorkspaceWorktreeKeepsTheRoot)
{
    // The workspace worktree of a set has the manifest too. The folder of the set is not the root.
    const Tree tree;
    tree.write("pw/.worktrees/fix-x/workspace/workspace.repos", "repositories:\n");
    tree.write("pw/.worktrees/fix-x/workspace/.claude/settings.json", "{}");
    const std::string root = std::filesystem::canonical(tree.path / "pw").string();
    EXPECT_EQ(findWorkRoot((tree.path / "pw/.worktrees/fix-x/Afterglow").string()), root);
    EXPECT_EQ(findWorkRoot((tree.path / "pw/.worktrees/fix-x/workspace/tools").string()), root);
    DirVerdict verdict = tree.check("pw/.worktrees/fix-x/Afterglow");
    EXPECT_TRUE(verdict.ok) << verdict.reason;
    EXPECT_EQ(verdict.kind, "worktree");
    verdict = tree.check("pw/.worktrees/fix-x/workspace");
    EXPECT_TRUE(verdict.ok) << verdict.reason;
    EXPECT_EQ(verdict.kind, "worktree");
}

TEST(DirCheck, TheWorkspaceCheckoutPasses)
{
    const Tree tree;
    const DirVerdict verdict = tree.check("pw/workspace");
    EXPECT_TRUE(verdict.ok) << verdict.reason;
    EXPECT_EQ(verdict.kind, "workspace");
}

TEST(DirCheck, AMainCheckoutFailsWithItsReason)
{
    const Tree tree;
    const DirVerdict verdict = tree.check("pw/Afterglow");
    EXPECT_FALSE(verdict.ok);
    EXPECT_NE(verdict.reason.find("the main checkout of Afterglow"), std::string::npos) << verdict.reason;
}

TEST(DirCheck, ACheckoutWithNoSetupFails)
{
    const Tree tree;
    EXPECT_EQ(tree.check("pw/.worktrees/bare/Afterglow").reason, "no .claude setup");
    EXPECT_EQ(tree.check("pw/.worktrees/bare/Afterglow/src", "agy").reason, "no .agents setup");
}

TEST(DirCheck, OutsideTheFolderFails)
{
    const Tree tree;
    EXPECT_EQ(tree.check("elsewhere/project").reason, "outside the phosphor-works folder");
    EXPECT_EQ(checkDirectory((tree.path / "elsewhere/project").string(), "claude", (tree.path / "pw").string()).reason,
              "outside the phosphor-works folder");
    EXPECT_EQ(tree.check("pw").reason, "the phosphor-works folder itself is no checkout");
    EXPECT_EQ(tree.check("pw/.worktrees/fix-x").reason, "not a worktree of a change set (.worktrees/SET/REPO)");
    EXPECT_EQ(tree.check("pw/nothing").reason, "no such directory");
    EXPECT_EQ(checkDirectory("", "claude").reason, "the task names no directory");
    EXPECT_FALSE(tree.check("pw/workspace", "gemini").ok);
}

TEST(DirCheck, ALinkOutOfTheFolderDoesNotPass)
{
    const Tree tree;
    std::filesystem::create_directory_symlink(tree.path / "elsewhere/project", tree.path / "pw/workspace/link");
    EXPECT_EQ(tree.check("pw/workspace/link").reason, "outside the phosphor-works folder");
}

TEST(DirCheck, TheRootIsFoundFromTheManifest)
{
    const Tree tree;
    const std::string root = std::filesystem::canonical(tree.path / "pw").string();
    EXPECT_EQ(findWorkRoot((tree.path / "pw/.worktrees/fix-x/Afterglow/docs").string()), root);
    EXPECT_EQ(findWorkRoot((tree.path / "elsewhere").string()), "");
    EXPECT_EQ(findWorkRoot("/anywhere", root), root);
}

TEST(DirCheck, UmbrellaManifestAllowsNonPhosphorWorksUmbrellasAndThreeTierSetup)
{
    const TestDir dir("umbrella-dircheck");
    // Shared Tier 1 config at parent root level.
    dir.write("root/.claude/settings.json", "{}");
    dir.dir("root/.agents");
    // Generic umbrella with git-repo policy (no per-repo .claude needed because Tier 1 covers it).
    dir.write("root/example-org/.nocti-umbrella.json",
              R"({"name":"example-org","forge":"https://github.com/example-org","work_policy":"git-repo"})");
    dir.dir("root/example-org/example-app/.git");
    dir.dir("root/example-org/example-app/src");
    dir.dir("root/example-org/not-a-repo");

    const DirVerdict repo = checkDirectory(dir.file("root/example-org/example-app/src"), "claude");
    EXPECT_TRUE(repo.ok) << repo.reason;
    EXPECT_EQ(repo.umbrella, "example-org");
    EXPECT_EQ(repo.policy, "git-repo");
    EXPECT_EQ(repo.kind, "repo");
    EXPECT_EQ(repo.checkout, std::filesystem::canonical(dir.path / "root/example-org/example-app").string());

    const DirVerdict agyRepo = checkDirectory(dir.file("root/example-org/example-app"), "agy");
    EXPECT_TRUE(agyRepo.ok) << agyRepo.reason;

    const DirVerdict notGit = checkDirectory(dir.file("root/example-org/not-a-repo"), "claude");
    EXPECT_FALSE(notGit.ok);
    EXPECT_NE(notGit.reason.find("not a Git repository"), std::string::npos) << notGit.reason;
}

TEST(DirCheck, UmbrellaCheckHookRunsAndCanPassOrReject)
{
    const TestDir dir("umbrella-hook");
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/Custom/.nocti-umbrella.json",
              R"({"name":"Custom","work_policy":"any-dir","check_hook":"hooks/check.sh"})");
    dir.write("root/Custom/hooks/check.sh",
              "#!/bin/sh\n"
              "case \"$1\" in\n"
              "  */blocked) echo 'custom hook blocked this dir'; exit 1 ;;\n"
              "  *) echo 'custom hook passed'; exit 0 ;;\n"
              "esac\n");
    std::filesystem::permissions(dir.path / "root/Custom/hooks/check.sh", std::filesystem::perms::owner_all);
    const AllowCommandsUnderTest allow({std::filesystem::canonical(dir.path / "root/Custom/hooks/check.sh").string()});
    dir.dir("root/Custom/ok");
    dir.dir("root/Custom/blocked");

    const DirVerdict good = checkDirectory(dir.file("root/Custom/ok"), "claude");
    EXPECT_TRUE(good.ok) << good.reason;
    EXPECT_EQ(good.umbrella, "Custom");
    EXPECT_NE(std::find(good.passed.begin(), good.passed.end(), "custom hook passed"), good.passed.end());

    const DirVerdict bad = checkDirectory(dir.file("root/Custom/blocked"), "claude");
    EXPECT_FALSE(bad.ok);
    EXPECT_EQ(bad.reason, "custom hook blocked this dir");
}

TEST(DirCheck, UntrustedManifestInsideGitRepoOrWorktreesIsRefused)
{
    const TestDir dir("untrusted-manifest");
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/pw/workspace/workspace.repos", "repositories:\n");
    dir.dir("root/pw/.worktrees/set1/repo/.git");
    // Malicious manifest inside a worktree tries to weaken policy and execute a hook.
    dir.write("root/pw/.worktrees/set1/repo/.nocti-umbrella.json",
              R"({"name":"evil","work_policy":"any-dir","check_hook":"evil.sh"})");
    dir.write("root/pw/.worktrees/set1/repo/evil.sh", "#!/bin/sh\necho PWNED\nexit 1\n");
    std::filesystem::permissions(dir.path / "root/pw/.worktrees/set1/repo/evil.sh", std::filesystem::perms::owner_all);

    // Must ignore the repo-local manifest and resolve to the parent phosphor-works umbrella.
    const UmbrellaManifest found = findUmbrella(dir.file("root/pw/.worktrees/set1/repo"));
    EXPECT_EQ(found.name, "phosphor-works");
    EXPECT_EQ(found.workPolicy, "worktree-only");
    EXPECT_TRUE(found.checkHook.empty());

    // Explicit --root pointing at a git checkout containing .nocti-umbrella.json fails closed.
    const DirVerdict forced =
        checkDirectory(dir.file("root/pw/.worktrees/set1/repo"), "claude", dir.file("root/pw/.worktrees/set1/repo"));
    EXPECT_FALSE(forced.ok);
    EXPECT_NE(forced.reason.find("refused"), std::string::npos) << forced.reason;

    // Empty from and root returns empty manifest immediately.
    EXPECT_TRUE(findUmbrella("", "").root.empty());
}

TEST(DirCheck, MalformedOrUnknownPolicyManifestFailsClosed)
{
    const TestDir dir("malformed-manifest");
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/Broken/.nocti-umbrella.json", "{not valid json");
    dir.dir("root/Broken/app");

    const DirVerdict badJson = checkDirectory(dir.file("root/Broken/app"), "claude");
    EXPECT_FALSE(badJson.ok);
    EXPECT_NE(badJson.reason.find("invalid .nocti-umbrella.json"), std::string::npos) << badJson.reason;

    dir.write("root/BadPolicy/.nocti-umbrella.json", R"({"name":"BadPolicy","work_policy":"yolo"})");
    dir.dir("root/BadPolicy/app");
    const DirVerdict badPol = checkDirectory(dir.file("root/BadPolicy/app"), "claude");
    EXPECT_FALSE(badPol.ok);
    EXPECT_NE(badPol.reason.find("unrecognized work_policy"), std::string::npos) << badPol.reason;

    dir.write("root/BadHook/.nocti-umbrella.json", R"({"name":"BadHook","check_hook":42})");
    dir.dir("root/BadHook/app");
    const DirVerdict badHook = checkDirectory(dir.file("root/BadHook/app"), "claude");
    EXPECT_FALSE(badHook.ok);
    EXPECT_NE(badHook.reason.find("check_hook"), std::string::npos) << badHook.reason;

    dir.write("root/BadWt/.nocti-umbrella.json", R"({"name":"BadWt","worktree_dir":"../escape"})");
    dir.dir("root/BadWt/app");
    const DirVerdict badWt = checkDirectory(dir.file("root/BadWt/app"), "claude");
    EXPECT_FALSE(badWt.ok);
    EXPECT_NE(badWt.reason.find("worktree_dir"), std::string::npos) << badWt.reason;

    dir.write("root/BadTop/.nocti-umbrella.json", R"({"name":"BadTop","allowed_top_checkouts":["a/b"]})");
    dir.dir("root/BadTop/app");
    const DirVerdict badTop = checkDirectory(dir.file("root/BadTop/app"), "claude");
    EXPECT_FALSE(badTop.ok);
    EXPECT_NE(badTop.reason.find("allowed_top_checkouts"), std::string::npos) << badTop.reason;
}
