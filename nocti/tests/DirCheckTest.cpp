// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DirCheck.h"

#include "TestDir.h"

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
